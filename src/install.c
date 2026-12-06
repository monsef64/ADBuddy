// ADBuddy - APK / XAPK / APKS installation
//
// * .apk           -> push to /data/local/tmp, `pm install`
// * .xapk/.apks/.apkm/.zip
//                  -> unzip every *.apk inside, push them and install them as one
//                     split-APK session (pm install-create / install-write / install-commit).
//                     OBB expansion files (Android/obb/<pkg>/*.obb) are copied to
//                     /sdcard/Android/obb/<pkg>/.
#include "install.h"
#include "core.h"
#include "adb.h"
#include "util.h"
#include "platform.h"

#include "miniz.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

#define REMOTE_TMP_DIR "/data/local/tmp"

bool install_is_package_file(const char *path) {
    return str_ends_with_ci(path, ".apk") || str_ends_with_ci(path, ".xapk") ||
           str_ends_with_ci(path, ".apks") || str_ends_with_ci(path, ".apkm");
}

typedef struct Progress {
    InstallCtx *ctx;
    uint64_t    base;
    uint64_t    total;
} Progress;

static bool push_progress(void *ud, uint64_t bytesThisFile) {
    Progress *p = (Progress *)ud;
    p->ctx->set_progress(p->ctx->ud, p->base + bytesThisFile, p->total);
    return !p->ctx->is_cancelled(p->ctx->ud);
}

static void set_msg(InstallCtx *ctx, const char *fmt, const char *arg) {
    snprintf(ctx->message, sizeof(ctx->message), fmt, arg ? arg : "");
}

// Extracts the most useful line out of pm output ("Failure [INSTALL_FAILED_...]").
static void summarize_pm_output(const char *out, char *dst, size_t cap) {
    const char *f = strstr(out, "Failure");
    if (!f) f = strstr(out, "Error");
    if (!f) f = strstr(out, "Exception");
    if (!f) f = out;
    size_t n = strcspn(f, "\n");
    if (n >= cap) n = cap - 1;
    memcpy(dst, f, n);
    dst[n] = 0;
    if (!dst[0]) str_copy(dst, cap, "pm returned no output");
}

static void build_flags(int flags, char *dst, size_t cap) {
    dst[0] = 0;
    if (flags & INSTALL_REPLACE)   strncat(dst, " -r", cap - strlen(dst) - 1);
    if (flags & INSTALL_DOWNGRADE) strncat(dst, " -d", cap - strlen(dst) - 1);
    if (flags & INSTALL_GRANT)     strncat(dst, " -g", cap - strlen(dst) - 1);
    if (flags & INSTALL_TEST)      strncat(dst, " -t", cap - strlen(dst) - 1);
}

static bool push_file(InstallCtx *ctx, const char *local, const char *remote, Progress *pr) {
    AdbConn c;
    if (!adb_sync_open(&c, ctx->serial, ctx->features)) { set_msg(ctx, _("Connection failed: %s"), c.err); return false; }
    bool ok = adb_sync_push(&c, local, remote, 0100644, 0, push_progress, pr);
    if (!ok) {
        if (ctx->is_cancelled(ctx->ud)) set_msg(ctx, "%s", _("Cancelled"));
        else set_msg(ctx, _("Upload failed: %s"), c.err);
    }
    adb_sync_close(&c);
    return ok;
}

static void remote_rm(InstallCtx *ctx, const char *path) {
    char cmd[PLAT_PATH_MAX + 32], out[512], err[ADB_ERR_MAX];
    str_copy(cmd, sizeof(cmd), "rm -rf");
    shell_append_arg(cmd, sizeof(cmd), path);
    adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err));
}

// Single APK ------------------------------------------------------------------
static bool install_single(InstallCtx *ctx, const char *localApk, uint64_t size, uint64_t baseDone, uint64_t total) {
    char remote[256];
    snprintf(remote, sizeof(remote), REMOTE_TMP_DIR "/adbuddy-%d.apk", ctx->taskId);
    ctx->set_detail(ctx->ud, _("Uploading APK to device..."));
    Progress pr = { ctx, baseDone, total ? total : size };
    if (!push_file(ctx, localApk, remote, &pr)) { remote_rm(ctx, remote); return false; }
    if (ctx->is_cancelled(ctx->ud)) { remote_rm(ctx, remote); set_msg(ctx, "%s", _("Cancelled")); return false; }

    ctx->set_detail(ctx->ud, _("Installing (pm install)..."));
    char flags[32], cmd[512], out[4096], err[ADB_ERR_MAX];
    build_flags(ctx->flags, flags, sizeof(flags));
    snprintf(cmd, sizeof(cmd), "pm install%s", flags);
    shell_append_arg(cmd, sizeof(cmd), remote);
    bool okShell = adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err));
    remote_rm(ctx, remote);
    if (!okShell) { set_msg(ctx, _("Install failed: %s"), err); return false; }
    if (strstr(out, "Success")) { set_msg(ctx, "%s", _("Installed successfully")); return true; }
    char sum[400];
    summarize_pm_output(out, sum, sizeof(sum));
    // show the user's file name instead of our temporary path
    char *hit = strstr(sum, remote);
    if (hit) {
        char fixed[400];
        snprintf(fixed, sizeof(fixed), "%.*s%s%s", (int)(hit - sum), sum, path_basename(localApk), hit + strlen(remote));
        str_copy(sum, sizeof(sum), fixed);
    }
    set_msg(ctx, "%s", sum);
    return false;
}

// Zip based bundles -----------------------------------------------------------
typedef struct ZipItem {
    mz_uint  index;
    char     name[512];
    uint64_t size;
} ZipItem;

typedef struct ExtractCtx {
    FILE       *f;
    InstallCtx *ctx;
    uint64_t    base;
    uint64_t    total;
    uint64_t    lastReport;
} ExtractCtx;

static size_t extract_write(void *opaque, mz_uint64 ofs, const void *buf, size_t n) {
    ExtractCtx *e = (ExtractCtx *)opaque;
    (void)ofs;
    if (e->ctx->is_cancelled(e->ctx->ud)) return 0;
    if (fwrite(buf, 1, n, e->f) != n) return 0;
    uint64_t done = (uint64_t)ofs + n;
    if (done - e->lastReport > 256 * 1024) {
        e->lastReport = done;
        e->ctx->set_progress(e->ctx->ud, e->base + done, e->total);
    }
    return n;
}

static bool extract_entry(InstallCtx *ctx, mz_zip_archive *zip, ZipItem *it, const char *dest, uint64_t base, uint64_t total) {
    FILE *f = plat_fopen(dest, "wb");
    if (!f) { set_msg(ctx, _("Cannot create temp file %s"), dest); return false; }
    ExtractCtx e = { f, ctx, base, total, 0 };
    mz_bool ok = mz_zip_reader_extract_to_callback(zip, it->index, extract_write, &e, 0);
    fclose(f);
    if (!ok) {
        if (ctx->is_cancelled(ctx->ud)) set_msg(ctx, "%s", _("Cancelled"));
        else snprintf(ctx->message, sizeof(ctx->message), _("Failed to extract %s (%s)"), it->name, mz_zip_get_error_string(mz_zip_get_last_error(zip)));
        return false;
    }
    return true;
}

// Very small JSON helper: finds "key" : "value" and copies value.
static bool json_find_string(const char *json, const char *key, char *out, size_t cap) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (*p != ':') return false;
    p++;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (*p != '"') return false;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[o++] = *p++;
    }
    out[o] = 0;
    return o > 0;
}

static bool valid_package_name(const char *s) {
    if (!s[0]) return false;
    for (const char *p = s; *p; p++)
        if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '_')) return false;
    return true;
}

static bool install_bundle(InstallCtx *ctx) {
    FILE *zf = plat_fopen(ctx->path, "rb");
    if (!zf) { set_msg(ctx, _("Cannot open %s"), ctx->path); return false; }
    plat_fseek64(zf, 0, SEEK_END);
    int64_t zsize = plat_ftell64(zf);
    plat_fseek64(zf, 0, SEEK_SET);

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_cfile(&zip, zf, (mz_uint64)zsize, 0)) {
        fclose(zf);
        set_msg(ctx, _("Not a valid XAPK/APKS archive: %s"), mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
        return false;
    }

    ZipItem *apks = NULL, *obbs = NULL;
    int apkCount = 0, obbCount = 0;
    char pkg[256] = { 0 };
    uint64_t apkBytes = 0, obbBytes = 0;
    bool encrypted = false;

    mz_uint n = mz_zip_reader_get_num_files(&zip);
    apks = (ZipItem *)calloc(n ? n : 1, sizeof(ZipItem));
    obbs = (ZipItem *)calloc(n ? n : 1, sizeof(ZipItem));
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        if (st.m_is_encrypted) { encrypted = true; continue; }
        const char *name = st.m_filename;
        if (str_ends_with_ci(name, ".apk")) {
            ZipItem *it = &apks[apkCount++];
            it->index = i; str_copy(it->name, sizeof(it->name), name); it->size = st.m_uncomp_size;
            apkBytes += st.m_uncomp_size;
        } else if (str_ends_with_ci(name, ".obb")) {
            ZipItem *it = &obbs[obbCount++];
            it->index = i; str_copy(it->name, sizeof(it->name), name); it->size = st.m_uncomp_size;
            obbBytes += st.m_uncomp_size;
        } else if (!str_cmp_ci(name, "manifest.json") && st.m_uncomp_size < 4 * 1024 * 1024) {
            size_t sz = 0;
            char *json = (char *)mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
            if (json) {
                char *z = (char *)malloc(sz + 1);
                memcpy(z, json, sz);
                z[sz] = 0;
                if (!json_find_string(z, "package_name", pkg, sizeof(pkg))) json_find_string(z, "pname", pkg, sizeof(pkg));
                free(z);
                mz_free(json);
            }
        }
    }

    bool ok = false;
    char localDir[PLAT_PATH_MAX];
    snprintf(localDir, sizeof(localDir), "%s%sinstall-%d", plat_app_temp_dir(), PLAT_SEP_STR, ctx->taskId);
    char remoteDir[256];
    snprintf(remoteDir, sizeof(remoteDir), REMOTE_TMP_DIR "/adbuddy-install-%d", ctx->taskId);

    if (apkCount == 0) {
        if (encrypted) set_msg(ctx, "%s", _("This archive is encrypted (e.g. newer .apkm files) and cannot be installed"));
        else set_msg(ctx, _("No APK files found inside %s"), path_basename(ctx->path));
        goto done;
    }
    if (pkg[0] && !valid_package_name(pkg)) pkg[0] = 0;

    plat_mkdirs(localDir);
    // progress: extract (apk+obb) + upload (apk+obb)
    uint64_t total = (apkBytes + obbBytes) * 2;
    uint64_t doneBytes = 0;
    if (total == 0) total = 1;

    // 1) extract APKs
    char **localApks = (char **)calloc((size_t)apkCount, sizeof(char *));
    for (int i = 0; i < apkCount; i++) {
        char detail[256];
        snprintf(detail, sizeof(detail), _("Extracting %s (%d/%d)"), path_basename(apks[i].name), i + 1, apkCount);
        ctx->set_detail(ctx->ud, detail);
        char dest[PLAT_PATH_MAX];
        snprintf(dest, sizeof(dest), "%s%s%02d.apk", localDir, PLAT_SEP_STR, i);
        if (!extract_entry(ctx, &zip, &apks[i], dest, doneBytes, total)) {
            for (int k = 0; k < i; k++) free(localApks[k]);
            free(localApks);
            goto done;
        }
        localApks[i] = (char *)malloc(strlen(dest) + 1);
        strcpy(localApks[i], dest);
        doneBytes += apks[i].size;
        ctx->set_progress(ctx->ud, doneBytes, total);
    }

    if (apkCount == 1) {
        ok = install_single(ctx, localApks[0], apks[0].size, doneBytes, total);
        doneBytes += apks[0].size;
    } else {
        // 2) upload all splits
        ok = true;
        char remoteApk[64][320];
        int maxSplits = apkCount < 64 ? apkCount : 64;
        if (apkCount > 64) { snprintf(ctx->message, sizeof(ctx->message), _("Too many split APKs (%d)"), apkCount); ok = false; }
        for (int i = 0; ok && i < maxSplits; i++) {
            char detail[256];
            snprintf(detail, sizeof(detail), _("Uploading %s (%d/%d)"), path_basename(apks[i].name), i + 1, apkCount);
            ctx->set_detail(ctx->ud, detail);
            snprintf(remoteApk[i], sizeof(remoteApk[i]), "%s/%02d.apk", remoteDir, i);
            Progress pr = { ctx, doneBytes, total };
            if (!push_file(ctx, localApks[i], remoteApk[i], &pr)) ok = false;
            doneBytes += apks[i].size;
        }
        // 3) install session
        if (ok && !ctx->is_cancelled(ctx->ud)) {
            ctx->set_detail(ctx->ud, _("Installing split APKs (pm install-create)..."));
            char flags[32], cmd[1024], out[4096], err[ADB_ERR_MAX];
            build_flags(ctx->flags, flags, sizeof(flags));
            snprintf(cmd, sizeof(cmd), "pm install-create%s -S %llu", flags, (unsigned long long)apkBytes);
            if (!adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err))) { set_msg(ctx, "install-create failed: %s", err); ok = false; }
            int session = -1;
            if (ok) {
                const char *lb = strchr(out, '[');
                if (strstr(out, "Success") && lb) session = atoi(lb + 1);
                if (session <= 0) {
                    char sum[400]; summarize_pm_output(out, sum, sizeof(sum));
                    set_msg(ctx, "install-create failed: %s", sum);
                    ok = false;
                }
            }
            for (int i = 0; ok && i < maxSplits; i++) {
                char detail[128];
                snprintf(detail, sizeof(detail), _("Writing split %d/%d..."), i + 1, apkCount);
                ctx->set_detail(ctx->ud, detail);
                snprintf(cmd, sizeof(cmd), "pm install-write -S %llu %d split_%02d.apk",
                         (unsigned long long)apks[i].size, session, i);
                shell_append_arg(cmd, sizeof(cmd), remoteApk[i]);
                if (!adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err)) || !strstr(out, "Success")) {
                    char sum[400]; summarize_pm_output(out, sum, sizeof(sum));
                    set_msg(ctx, "install-write failed: %s", sum);
                    ok = false;
                }
                if (ctx->is_cancelled(ctx->ud)) { set_msg(ctx, "%s", _("Cancelled")); ok = false; }
            }
            if (ok) {
                ctx->set_detail(ctx->ud, _("Committing install session..."));
                snprintf(cmd, sizeof(cmd), "pm install-commit %d", session);
                if (!adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err)) || !strstr(out, "Success")) {
                    char sum[400]; summarize_pm_output(out, sum, sizeof(sum));
                    set_msg(ctx, "%s", sum);
                    ok = false;
                } else {
                    snprintf(ctx->message, sizeof(ctx->message), _("Installed successfully (%d split APKs)"), apkCount);
                }
            } else if (session > 0) {
                snprintf(cmd, sizeof(cmd), "pm install-abandon %d", session);
                adb_shell(ctx->serial, cmd, out, sizeof(out), err, sizeof(err));
            }
        }
        remote_rm(ctx, remoteDir);
    }
    for (int i = 0; i < apkCount; i++) { plat_remove_file(localApks[i]); free(localApks[i]); }
    free(localApks);

    // 4) OBB expansion files
    if (ok && obbCount > 0) {
        int obbOk = 0;
        for (int i = 0; i < obbCount && !ctx->is_cancelled(ctx->ud); i++) {
            const char *name = obbs[i].name;
            char remote[PLAT_PATH_MAX];
            const char *rel = strstr(name, "Android/obb/");
            if (rel) snprintf(remote, sizeof(remote), "/sdcard/%s", rel);
            else if (pkg[0]) snprintf(remote, sizeof(remote), "/sdcard/Android/obb/%s/%s", pkg, path_basename(name));
            else continue;
            char detail[256];
            snprintf(detail, sizeof(detail), _("Copying OBB %s (%d/%d)"), path_basename(name), i + 1, obbCount);
            ctx->set_detail(ctx->ud, detail);
            char dest[PLAT_PATH_MAX];
            snprintf(dest, sizeof(dest), "%s%sobb-%02d.obb", localDir, PLAT_SEP_STR, i);
            if (!extract_entry(ctx, &zip, &obbs[i], dest, doneBytes, total)) break;
            doneBytes += obbs[i].size;
            Progress pr = { ctx, doneBytes, total };
            AdbConn c;
            if (adb_sync_open(&c, ctx->serial, ctx->features)) {
                if (adb_sync_push(&c, dest, remote, 0100644, 0, push_progress, &pr)) obbOk++;
                adb_sync_close(&c);
            }
            doneBytes += obbs[i].size;
            plat_remove_file(dest);
        }
        size_t len = strlen(ctx->message);
        snprintf(ctx->message + len, sizeof(ctx->message) - len, _n(" + %d/%d OBB file", " + %d/%d OBB files", obbCount), obbOk, obbCount);
        if (obbOk != obbCount && !ctx->is_cancelled(ctx->ud)) ok = false;
    }
    ctx->set_progress(ctx->ud, total, total);

done:
    mz_zip_reader_end(&zip);
    fclose(zf);
    free(apks);
    free(obbs);
    plat_remove_tree(localDir);
    return ok;
}

bool install_run(InstallCtx *ctx) {
    bool isDir = false;
    uint64_t size = 0;
    if (!plat_stat(ctx->path, &isDir, &size, NULL) || isDir) {
        set_msg(ctx, _("File not found: %s"), ctx->path);
        return false;
    }
    if (str_ends_with_ci(ctx->path, ".apk")) {
        ctx->set_progress(ctx->ud, 0, size ? size : 1);
        return install_single(ctx, ctx->path, size, 0, size);
    }
    return install_bundle(ctx);
}
