// ADBuddy - minimal ADB client (host protocol + SYNC protocol)
//
// Protocol references (AOSP): packages/modules/adb/SERVICES.TXT, SYNC.TXT,
// file_sync_protocol.h. Everything is little endian.
#include "adb.h"
#include "util.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static char g_adbHost[64] = "127.0.0.1";
static int  g_adbPort = 5037;
static char g_adbExe[PLAT_PATH_MAX];

#define SYNC_DATA_MAX (64 * 1024)
#define CONNECT_TIMEOUT_MS 1500
#define IO_TIMEOUT_MS 30000

void adb_set_server(const char *host, int port) {
    str_copy(g_adbHost, sizeof(g_adbHost), host);
    g_adbPort = port;
}

bool adb_server_running(int timeoutMs) {
    PlatSocket s = plat_tcp_connect(g_adbHost, g_adbPort, timeoutMs);
    if (s == PLAT_INVALID_SOCKET) return false;
    plat_sock_close(s);
    return true;
}

void adb_set_executable(const char *path) { str_copy(g_adbExe, sizeof(g_adbExe), path); }
const char *adb_get_executable(void) { return g_adbExe; }

static void set_err(char *err, size_t cap, const char *fmt, const char *arg) {
    if (!err || !cap) return;
    snprintf(err, cap, fmt, arg ? arg : "");
}

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const unsigned char *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
static void wr32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff); p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff); p[3] = (unsigned char)((v >> 24) & 0xff);
}

// ---------------------------------------------------------------------------
// Host protocol
// ---------------------------------------------------------------------------
static PlatSocket server_connect(char *err, size_t cap) {
    PlatSocket s = plat_tcp_connect(g_adbHost, g_adbPort, CONNECT_TIMEOUT_MS);
    if (s == PLAT_INVALID_SOCKET) {
        set_err(err, cap, "%s", _("Cannot connect to the adb server"));
        return s;
    }
    plat_sock_set_timeout(s, IO_TIMEOUT_MS);
    return s;
}

static bool send_request(PlatSocket s, const char *req) {
    size_t n = strlen(req);
    char hdr[5];
    snprintf(hdr, sizeof(hdr), "%04x", (unsigned)n);
    return plat_sock_send_all(s, hdr, 4) && plat_sock_send_all(s, req, n);
}

static bool read_hex_len(PlatSocket s, uint32_t *len) {
    char hex[5] = { 0 };
    if (!plat_sock_recv_all(s, hex, 4)) return false;
    *len = (uint32_t)strtoul(hex, NULL, 16);
    return true;
}

// Reads "OKAY" or "FAIL<hexlen><msg>"
static bool read_status(PlatSocket s, char *err, size_t cap) {
    char st[4];
    if (!plat_sock_recv_all(s, st, 4)) { set_err(err, cap, "adb server closed the connection%s", ""); return false; }
    if (!memcmp(st, "OKAY", 4)) return true;
    if (!memcmp(st, "FAIL", 4)) {
        uint32_t len = 0;
        char msg[ADB_ERR_MAX] = { 0 };
        if (read_hex_len(s, &len)) {
            uint32_t take = len < sizeof(msg) - 1 ? len : (uint32_t)sizeof(msg) - 1;
            if (plat_sock_recv_all(s, msg, take)) msg[take] = 0;
        }
        set_err(err, cap, "%s", msg[0] ? msg : "adb: request failed");
        return false;
    }
    set_err(err, cap, "adb: unexpected protocol response%s", "");
    return false;
}

static char *read_hex_payload(PlatSocket s) {
    uint32_t len = 0;
    if (!read_hex_len(s, &len)) return NULL;
    char *buf = (char *)malloc(len + 1);
    if (len && !plat_sock_recv_all(s, buf, len)) { free(buf); return NULL; }
    buf[len] = 0;
    return buf;
}

static PlatSocket host_query(const char *req, char *err, size_t cap) {
    PlatSocket s = server_connect(err, cap);
    if (s == PLAT_INVALID_SOCKET) return s;
    if (!send_request(s, req) || !read_status(s, err, cap)) {
        plat_sock_close(s);
        return PLAT_INVALID_SOCKET;
    }
    return s;
}

static PlatSocket open_transport(const char *serial, const char *service, char *err, size_t cap) {
    char req[512];
    snprintf(req, sizeof(req), "host:transport:%s", serial);
    PlatSocket s = host_query(req, err, cap);
    if (s == PLAT_INVALID_SOCKET) return s;
    if (!send_request(s, service) || !read_status(s, err, cap)) {
        plat_sock_close(s);
        return PLAT_INVALID_SOCKET;
    }
    return s;
}

PlatSocket adb_open_service(const char *serial, const char *service, char *err, size_t errCap) {
    return open_transport(serial, service, err, errCap);
}

bool adb_ensure_server(char *err, size_t cap) {
    PlatSocket s = plat_tcp_connect(g_adbHost, g_adbPort, 500);
    if (s != PLAT_INVALID_SOCKET) { plat_sock_close(s); return true; }

    if (!g_adbExe[0] && !plat_find_adb(g_adbExe, sizeof(g_adbExe))) {
        set_err(err, cap, "%s", _("adb server is not running and the adb executable was not found. Install Android platform-tools or put adb next to ADBuddy."));
        return false;
    }
    const char *args[] = { "start-server", NULL };
    char out[2048];
    int rc = plat_run_process(g_adbExe, args, out, sizeof(out), 20000);
    if (rc != 0) {
        char msg[ADB_ERR_MAX];
        snprintf(msg, sizeof(msg), _("Failed to start adb server (%s), exit code %d"), g_adbExe, rc);
        set_err(err, cap, "%s", msg);
        return false;
    }
    for (int i = 0; i < 20; i++) {
        s = plat_tcp_connect(g_adbHost, g_adbPort, 500);
        if (s != PLAT_INVALID_SOCKET) { plat_sock_close(s); return true; }
        plat_sleep_ms(250);
    }
    set_err(err, cap, "%s", _("adb server did not come up"));
    return false;
}

int adb_list_devices(AdbDevice *out, int max, char *err, size_t cap) {
    PlatSocket s = host_query("host:devices-l", err, cap);
    if (s == PLAT_INVALID_SOCKET) return -1;
    char *payload = read_hex_payload(s);
    plat_sock_close(s);
    if (!payload) { set_err(err, cap, "%s", _("Failed to read device list")); return -1; }

    int count = 0;
    char *save = NULL;
    for (char *line = strtok_r_compat(payload, "\n", &save); line && count < max; line = strtok_r_compat(NULL, "\n", &save)) {
        str_trim(line);
        if (!line[0]) continue;
        AdbDevice *d = &out[count];
        memset(d, 0, sizeof(*d));
        // serial
        char *p = line;
        size_t n = strcspn(p, " \t");
        if (n >= sizeof(d->serial)) n = sizeof(d->serial) - 1;
        memcpy(d->serial, p, n);
        d->serial[n] = 0;
        p += strcspn(p, " \t");
        p += strspn(p, " \t");
        // state (may be "no permissions (...)")
        if (str_starts_with(p, "no permissions")) {
            str_copy(d->state, sizeof(d->state), "no permissions");
            p += strlen(p);
        } else {
            n = strcspn(p, " \t");
            if (n >= sizeof(d->state)) n = sizeof(d->state) - 1;
            memcpy(d->state, p, n);
            d->state[n] = 0;
            p += strcspn(p, " \t");
        }
        // key:value attributes
        while (*p) {
            p += strspn(p, " \t");
            n = strcspn(p, " \t");
            char tok[256];
            size_t tn = n < sizeof(tok) - 1 ? n : sizeof(tok) - 1;
            memcpy(tok, p, tn);
            tok[tn] = 0;
            p += n;
            char *colon = strchr(tok, ':');
            if (!colon) continue;
            *colon = 0;
            const char *val = colon + 1;
            if (!strcmp(tok, "model")) str_copy(d->model, sizeof(d->model), val);
            else if (!strcmp(tok, "product")) str_copy(d->product, sizeof(d->product), val);
            else if (!strcmp(tok, "device")) str_copy(d->device, sizeof(d->device), val);
            else if (!strcmp(tok, "transport_id")) str_copy(d->transportId, sizeof(d->transportId), val);
        }
        for (char *c = d->model; *c; c++) if (*c == '_') *c = ' ';
        count++;
    }
    free(payload);
    return count;
}

bool adb_get_features(const char *serial, char *out, size_t cap, char *err, size_t errCap) {
    char req[256];
    snprintf(req, sizeof(req), "host-serial:%s:features", serial);
    PlatSocket s = host_query(req, err, errCap);
    if (s == PLAT_INVALID_SOCKET) return false;
    char *payload = read_hex_payload(s);
    plat_sock_close(s);
    if (!payload) return false;
    str_copy(out, cap, payload);
    free(payload);
    return true;
}

bool adb_shell(const char *serial, const char *cmd, char *out, size_t cap, char *err, size_t errCap) {
    size_t svcLen = strlen(cmd) + 16;
    char *svc = (char *)malloc(svcLen);
    snprintf(svc, svcLen, "shell:%s", cmd);
    PlatSocket s = open_transport(serial, svc, err, errCap);
    free(svc);
    if (s == PLAT_INVALID_SOCKET) return false;
    plat_sock_set_timeout(s, 10 * 60 * 1000);  // pm install can be slow
    size_t used = 0;
    if (cap) out[0] = 0;
    char buf[8192];
    for (;;) {
        int n = plat_sock_recv_some(s, buf, sizeof(buf));
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\r') continue;     // legacy PTY shells emit \r\n
            if (used + 1 < cap) out[used++] = buf[i];
        }
    }
    if (cap) out[used] = 0;
    plat_sock_close(s);
    return true;
}

bool adb_shell_rc(const char *serial, const char *cmd, char *out, size_t cap, int *exitCode, char *err, size_t errCap) {
    size_t len = strlen(cmd) + 64;
    char *wrapped = (char *)malloc(len);
    snprintf(wrapped, len, "{ %s ; } 2>&1; echo \"__ADBUDDY_RC=$?\"", cmd);
    bool ok = adb_shell(serial, wrapped, out, cap, err, errCap);
    free(wrapped);
    if (!ok) return false;
    if (exitCode) *exitCode = -1;
    char *marker = NULL, *p = out;
    while ((p = strstr(p, "__ADBUDDY_RC=")) != NULL) { marker = p; p++; }
    if (marker) {
        if (exitCode) *exitCode = atoi(marker + 13);
        *marker = 0;
        str_trim(out);
    }
    return true;
}

// ---------------------------------------------------------------------------
// SYNC protocol
// ---------------------------------------------------------------------------
static bool sync_send_req(AdbConn *c, const char *id, const void *data, uint32_t len) {
    unsigned char hdr[8];
    memcpy(hdr, id, 4);
    wr32(hdr + 4, len);
    if (!plat_sock_send_all(c->sock, hdr, 8)) return false;
    if (len && !plat_sock_send_all(c->sock, data, len)) return false;
    return true;
}

static void sync_read_fail(AdbConn *c, uint32_t len) {
    char msg[ADB_ERR_MAX];
    uint32_t take = len < sizeof(msg) - 1 ? len : (uint32_t)sizeof(msg) - 1;
    if (!plat_sock_recv_all(c->sock, msg, take)) take = 0;
    msg[take] = 0;
    // drain the rest
    char tmp[256];
    uint32_t rest = len - take;
    while (rest > 0) {
        uint32_t n = rest < sizeof(tmp) ? rest : (uint32_t)sizeof(tmp);
        if (!plat_sock_recv_all(c->sock, tmp, n)) break;
        rest -= n;
    }
    snprintf(c->err, sizeof(c->err), "%s", msg[0] ? msg : "device reported failure");
}

bool adb_sync_open(AdbConn *c, const char *serial, const char *features) {
    memset(c, 0, sizeof(*c));
    c->sock = PLAT_INVALID_SOCKET;
    c->sock = open_transport(serial, "sync:", c->err, sizeof(c->err));
    if (c->sock == PLAT_INVALID_SOCKET) return false;
    if (features) {
        // feature names are comma separated; match whole tokens
        char buf[2048];
        str_copy(buf, sizeof(buf), features);
        char *save = NULL;
        for (char *t = strtok_r_compat(buf, ",", &save); t; t = strtok_r_compat(NULL, ",", &save)) {
            if (!strcmp(t, "ls_v2")) c->lsV2 = true;
            if (!strcmp(t, "stat_v2")) c->statV2 = true;
        }
    }
    return true;
}

void adb_sync_close(AdbConn *c) {
    if (c->sock != PLAT_INVALID_SOCKET) {
        sync_send_req(c, "QUIT", NULL, 0);
        plat_sock_close(c->sock);
        c->sock = PLAT_INVALID_SOCKET;
    }
}

void adb_free_entries(AdbEntry *entries, int count) {
    if (!entries) return;
    for (int i = 0; i < count; i++) free(entries[i].name);
    free(entries);
}

int adb_sync_list(AdbConn *c, const char *path, AdbEntry **outEntries) {
    *outEntries = NULL;
    if (c->sock == PLAT_INVALID_SOCKET) { snprintf(c->err, sizeof(c->err), "not connected"); return -1; }
    const char *id = c->lsV2 ? "LIS2" : "LIST";
    if (!sync_send_req(c, id, path, (uint32_t)strlen(path))) { snprintf(c->err, sizeof(c->err), _("connection lost")); return -1; }

    int count = 0, cap = 64;
    AdbEntry *arr = (AdbEntry *)malloc(sizeof(AdbEntry) * (size_t)cap);
    const size_t hdrSize = c->lsV2 ? 72 : 16;
    unsigned char hdr[4 + 72];
    for (;;) {
        if (!plat_sock_recv_all(c->sock, hdr, 4 + hdrSize)) {
            snprintf(c->err, sizeof(c->err), "connection lost while listing");
            adb_free_entries(arr, count);
            return -1;
        }
        if (!memcmp(hdr, "DONE", 4)) break;
        if (!memcmp(hdr, "FAIL", 4)) {
            // FAIL carries len in the first 4 bytes after id; we already consumed hdrSize bytes,
            // which can include part of the message. Treat as a generic error.
            snprintf(c->err, sizeof(c->err), "failed to list directory");
            adb_free_entries(arr, count);
            return -1;
        }
        uint32_t mode, namelen, error = 0;
        uint64_t size;
        int64_t mtime;
        const unsigned char *b = hdr + 4;
        if (c->lsV2) {
            if (memcmp(hdr, "DNT2", 4) != 0) { snprintf(c->err, sizeof(c->err), "protocol error (LIS2)"); adb_free_entries(arr, count); return -1; }
            error = rd32(b);
            mode = rd32(b + 20);
            size = rd64(b + 36);
            mtime = (int64_t)rd64(b + 52);
            namelen = rd32(b + 68);
        } else {
            if (memcmp(hdr, "DENT", 4) != 0) { snprintf(c->err, sizeof(c->err), "protocol error (LIST)"); adb_free_entries(arr, count); return -1; }
            mode = rd32(b);
            size = rd32(b + 4);
            mtime = (int64_t)rd32(b + 8);
            namelen = rd32(b + 12);
        }
        if (namelen > 4096) { snprintf(c->err, sizeof(c->err), "protocol error (name length)"); adb_free_entries(arr, count); return -1; }
        char *name = (char *)malloc(namelen + 1);
        if (namelen && !plat_sock_recv_all(c->sock, name, namelen)) {
            free(name);
            snprintf(c->err, sizeof(c->err), "connection lost while listing");
            adb_free_entries(arr, count);
            return -1;
        }
        name[namelen] = 0;
        if (!strcmp(name, ".") || !strcmp(name, "..") || (error != 0 && mode == 0)) { free(name); continue; }
        if (count == cap) {
            cap *= 2;
            arr = (AdbEntry *)realloc(arr, sizeof(AdbEntry) * (size_t)cap);
        }
        AdbEntry *e = &arr[count++];
        e->name = name;
        e->mode = mode;
        e->size = size;
        e->mtime = mtime;
        e->isDir = (mode & ADB_MODE_FMT) == ADB_MODE_DIR;
        e->isLink = (mode & ADB_MODE_FMT) == ADB_MODE_LNK;
    }
    *outEntries = arr;
    return count;
}

bool adb_sync_stat(AdbConn *c, const char *path, uint32_t *mode, uint64_t *size, int64_t *mtime, bool *exists) {
    if (exists) *exists = false;
    if (c->sock == PLAT_INVALID_SOCKET) return false;
    if (c->statV2) {
        if (!sync_send_req(c, "STA2", path, (uint32_t)strlen(path))) return false;
        unsigned char r[4 + 68];
        if (!plat_sock_recv_all(c->sock, r, sizeof(r))) return false;
        if (memcmp(r, "STA2", 4) != 0) { snprintf(c->err, sizeof(c->err), "protocol error (STA2)"); return false; }
        const unsigned char *b = r + 4;
        uint32_t error = rd32(b);
        if (error != 0) return true;   // does not exist (or no permission)
        if (mode) *mode = rd32(b + 20);
        if (size) *size = rd64(b + 36);
        if (mtime) *mtime = (int64_t)rd64(b + 52);
        if (exists) *exists = true;
        return true;
    }
    if (!sync_send_req(c, "STAT", path, (uint32_t)strlen(path))) return false;
    unsigned char r[16];
    if (!plat_sock_recv_all(c->sock, r, sizeof(r))) return false;
    if (memcmp(r, "STAT", 4) != 0) { snprintf(c->err, sizeof(c->err), "protocol error (STAT)"); return false; }
    uint32_t m = rd32(r + 4);
    if (m == 0) return true;
    if (mode) *mode = m;
    if (size) *size = rd32(r + 8);
    if (mtime) *mtime = (int64_t)rd32(r + 12);
    if (exists) *exists = true;
    return true;
}

bool adb_sync_push(AdbConn *c, const char *localPath, const char *remotePath, uint32_t mode,
                   int64_t mtime, AdbProgressFn progress, void *ud) {
    if (c->sock == PLAT_INVALID_SOCKET) { snprintf(c->err, sizeof(c->err), "not connected"); return false; }
    if (strlen(remotePath) > 1000) { snprintf(c->err, sizeof(c->err), "remote path too long"); return false; }
    FILE *f = plat_fopen(localPath, "rb");
    if (!f) { snprintf(c->err, sizeof(c->err), _("cannot open %s"), localPath); return false; }

    char spec[1100];
    snprintf(spec, sizeof(spec), "%s,%u", remotePath, (unsigned)(mode ? mode : 0100644));
    if (!sync_send_req(c, "SEND", spec, (uint32_t)strlen(spec))) {
        fclose(f);
        snprintf(c->err, sizeof(c->err), _("connection lost"));
        return false;
    }
    unsigned char *buf = (unsigned char *)malloc(8 + SYNC_DATA_MAX);
    uint64_t sent = 0;
    bool ok = true;
    for (;;) {
        size_t n = fread(buf + 8, 1, SYNC_DATA_MAX, f);
        if (n == 0) break;
        memcpy(buf, "DATA", 4);
        wr32(buf + 4, (uint32_t)n);
        if (!plat_sock_send_all(c->sock, buf, 8 + n)) {
            snprintf(c->err, sizeof(c->err), "connection lost while sending data");
            ok = false;
            break;
        }
        sent += n;
        if (progress && !progress(ud, sent)) {
            snprintf(c->err, sizeof(c->err), _("Cancelled"));
            ok = false;
            break;
        }
    }
    if (ok && ferror(f)) { snprintf(c->err, sizeof(c->err), _("read error on %s"), localPath); ok = false; }
    fclose(f);
    free(buf);
    if (!ok) {
        // A partially sent file leaves the protocol in an undefined state: drop the connection.
        plat_sock_close(c->sock);
        c->sock = PLAT_INVALID_SOCKET;
        return false;
    }
    unsigned char done[8];
    memcpy(done, "DONE", 4);
    wr32(done + 4, (uint32_t)(mtime > 0 ? mtime : plat_unix_time()));
    if (!plat_sock_send_all(c->sock, done, 8)) { snprintf(c->err, sizeof(c->err), _("connection lost")); return false; }
    unsigned char r[8];
    if (!plat_sock_recv_all(c->sock, r, 8)) { snprintf(c->err, sizeof(c->err), "connection lost waiting for confirmation"); return false; }
    if (!memcmp(r, "OKAY", 4)) return true;
    if (!memcmp(r, "FAIL", 4)) { sync_read_fail(c, rd32(r + 4)); return false; }
    snprintf(c->err, sizeof(c->err), "protocol error (SEND)");
    return false;
}

bool adb_sync_pull(AdbConn *c, const char *remotePath, const char *localPath, AdbProgressFn progress, void *ud) {
    if (c->sock == PLAT_INVALID_SOCKET) { snprintf(c->err, sizeof(c->err), "not connected"); return false; }
    if (!sync_send_req(c, "RECV", remotePath, (uint32_t)strlen(remotePath))) {
        snprintf(c->err, sizeof(c->err), _("connection lost"));
        return false;
    }
    FILE *f = NULL;
    unsigned char *buf = (unsigned char *)malloc(SYNC_DATA_MAX);
    uint64_t got = 0;
    bool ok = false, broken = false;
    for (;;) {
        unsigned char hdr[8];
        if (!plat_sock_recv_all(c->sock, hdr, 8)) { snprintf(c->err, sizeof(c->err), "connection lost while receiving"); broken = true; break; }
        uint32_t len = rd32(hdr + 4);
        if (!memcmp(hdr, "DATA", 4)) {
            if (len > SYNC_DATA_MAX) { snprintf(c->err, sizeof(c->err), "protocol error (chunk too large)"); broken = true; break; }
            if (!plat_sock_recv_all(c->sock, buf, len)) { snprintf(c->err, sizeof(c->err), "connection lost while receiving"); broken = true; break; }
            if (!f) {
                f = plat_fopen(localPath, "wb");
                if (!f) { snprintf(c->err, sizeof(c->err), _("cannot create %s"), localPath); broken = true; break; }
            }
            if (fwrite(buf, 1, len, f) != len) { snprintf(c->err, sizeof(c->err), _("write error (disk full?)")); broken = true; break; }
            got += len;
            if (progress && !progress(ud, got)) { snprintf(c->err, sizeof(c->err), _("Cancelled")); broken = true; break; }
        } else if (!memcmp(hdr, "DONE", 4)) {
            if (!f) f = plat_fopen(localPath, "wb");   // empty file
            ok = f != NULL;
            if (!ok) snprintf(c->err, sizeof(c->err), _("cannot create %s"), localPath);
            break;
        } else if (!memcmp(hdr, "FAIL", 4)) {
            sync_read_fail(c, len);
            break;
        } else {
            snprintf(c->err, sizeof(c->err), "protocol error (RECV)");
            broken = true;
            break;
        }
    }
    free(buf);
    if (f) fclose(f);
    if (broken) {
        plat_sock_close(c->sock);
        c->sock = PLAT_INVALID_SOCKET;
    }
    if (!ok && f) plat_remove_file(localPath);
    return ok;
}
