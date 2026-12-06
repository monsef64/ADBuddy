#!/usr/bin/env python3
"""ADBuddy translation helper (development only; the build does not need Python).

  tools/i18n.py extract           scan src/*.c and write lang/adbuddy.pot
  tools/i18n.py update            merge the template into every lang/*.po
                                  (new strings are added untranslated, removed ones dropped)
  tools/i18n.py check [--strict]  report untranslated strings and printf mismatches;
                                  --strict fails on untranslated strings too
  tools/i18n.py stats             translated / total per language
  tools/i18n.py fromtsv CODE FILE build lang/CODE.po from "N<TAB>text[<TAB>plural forms...]"
                                  lines, N being the entry number in adbuddy.pot (1-based)
  tools/i18n.py totsv CODE        print lang/CODE.po in that numbered form

Strings are marked in the C sources with _("..."), _n("one", "other", n),
_c("context", "...") and N_("...") (mark only). Adjacent literals are joined.
Translations must keep the printf conversions (%s, %d, %.1f, ...) in the same order:
the Windows C runtime has no positional %1$s arguments.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG = os.path.join(ROOT, 'lang')
POT = os.path.join(LANG, 'adbuddy.pot')

# code -> (language name for the header, Plural-Forms)
PLURALS = {
    'ar': 'nplurals=6; plural=n==0 ? 0 : n==1 ? 1 : n==2 ? 2 : n%100>=3 && n%100<=10 ? 3 : n%100>=11 ? 4 : 5;',
    'bg': 'nplurals=2; plural=n != 1;',
    'bn': 'nplurals=2; plural=n != 1;',
    'ca': 'nplurals=2; plural=n != 1;',
    'cs': 'nplurals=3; plural=n==1 ? 0 : n>=2 && n<=4 ? 1 : 2;',
    'da': 'nplurals=2; plural=n != 1;',
    'de': 'nplurals=2; plural=n != 1;',
    'el': 'nplurals=2; plural=n != 1;',
    'es': 'nplurals=2; plural=n != 1;',
    'fa': 'nplurals=2; plural=n > 1;',
    'fi': 'nplurals=2; plural=n != 1;',
    'fil': 'nplurals=2; plural=n != 1 && n != 2 && n != 3 && (n % 10 == 4 || n % 10 == 6 || n % 10 == 9);',
    'fr': 'nplurals=2; plural=n > 1;',
    'he': 'nplurals=3; plural=n==1 ? 0 : n==2 ? 1 : 2;',
    'hi': 'nplurals=2; plural=n > 1;',
    'hr': 'nplurals=3; plural=n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2;',
    'hu': 'nplurals=2; plural=n != 1;',
    'id': 'nplurals=1; plural=0;',
    'it': 'nplurals=2; plural=n != 1;',
    'ja': 'nplurals=1; plural=0;',
    'ko': 'nplurals=1; plural=0;',
    'ms': 'nplurals=1; plural=0;',
    'nb': 'nplurals=2; plural=n != 1;',
    'nl': 'nplurals=2; plural=n != 1;',
    'pl': 'nplurals=3; plural=n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2;',
    'pt-BR': 'nplurals=2; plural=n > 1;',
    'pt-PT': 'nplurals=2; plural=n != 1;',
    'ro': 'nplurals=3; plural=n==1 ? 0 : (n==0 || (n%100>0 && n%100<20)) ? 1 : 2;',
    'ru': 'nplurals=3; plural=n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2;',
    'sk': 'nplurals=3; plural=n==1 ? 0 : n>=2 && n<=4 ? 1 : 2;',
    'sv': 'nplurals=2; plural=n != 1;',
    'sw': 'nplurals=2; plural=n != 1;',
    'ta': 'nplurals=2; plural=n != 1;',
    'th': 'nplurals=1; plural=0;',
    'tr': 'nplurals=2; plural=n != 1;',
    'uk': 'nplurals=3; plural=n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2;',
    'ur': 'nplurals=2; plural=n != 1;',
    'vi': 'nplurals=1; plural=0;',
    'zh-CN': 'nplurals=1; plural=0;',
    'zh-TW': 'nplurals=1; plural=0;',
}

LIT = r'"(?:[^"\\\n]|\\.)*"'
LITS = r'(?:%s\s*)+' % LIT


def c_unescape(lits):
    s = ''.join(re.findall(r'"((?:[^"\\\n]|\\.)*)"', lits))
    out, i = [], 0
    while i < len(s):
        ch = s[i]
        if ch == '\\' and i + 1 < len(s):
            e = s[i + 1]
            i += 2
            out.append({'n': '\n', 't': '\t', 'r': '\r', '"': '"', '\\': '\\', "'": "'", 'a': '\a'}.get(e, e))
            continue
        out.append(ch)
        i += 1
    return ''.join(out)


def po_escape(s):
    return s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t').replace('\r', '\\r')


def tsv_unescape(s):
    """Backslash escapes (\\n, \\t, \\\\, \\") of a TSV field; plain quotes are fine too."""
    out, i = [], 0
    while i < len(s):
        if s[i] == '\\' and i + 1 < len(s):
            out.append({'n': '\n', 't': '\t', 'r': '\r', '"': '"', '\\': '\\'}.get(s[i + 1], '\\' + s[i + 1]))
            i += 2
            continue
        out.append(s[i])
        i += 1
    return ''.join(out)


def po_unescape(s):
    return c_unescape('"%s"' % s)


class Entry:
    def __init__(self, msgid, plural=None, ctx=None):
        self.msgid, self.plural, self.ctx = msgid, plural, ctx
        self.refs, self.strs, self.fuzzy, self.comments = [], [], False, []

    @property
    def key(self):
        return (self.ctx, self.msgid)


def extract():
    entries, order = {}, []
    pats = [
        ('n', re.compile(r'\b_n\(\s*(%s),\s*(%s),' % (LITS, LITS))),
        ('c', re.compile(r'\b_c\(\s*(%s),\s*(%s)\)' % (LITS, LITS))),
        ('s', re.compile(r'(?<![A-Za-z0-9_])(?:_|N_)\(\s*(%s)\)' % LITS)),
    ]
    for name in sorted(os.listdir(os.path.join(ROOT, 'src'))):
        if not name.endswith('.c') or name == 'i18n.c':
            continue
        text = open(os.path.join(ROOT, 'src', name), encoding='utf-8').read()
        found = []
        for kind, pat in pats:
            for m in pat.finditer(text):
                line = text.count('\n', 0, m.start()) + 1
                if kind == 'n':
                    e = Entry(c_unescape(m.group(1)), c_unescape(m.group(2)))
                elif kind == 'c':
                    e = Entry(c_unescape(m.group(2)), None, c_unescape(m.group(1)))
                else:
                    e = Entry(c_unescape(m.group(1)))
                found.append((m.start(), line, e))
        for _, line, e in sorted(found, key=lambda t: t[0]):
            if e.key in entries:
                old = entries[e.key]
                if e.plural and not old.plural:
                    old.plural = e.plural
                old.refs.append('%s:%d' % (name, line))
                continue
            e.refs.append('src/%s:%d' % (name, line))
            entries[e.key] = e
            order.append(e)
    return order


def write_po(path, entries, header):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(header)
        for e in entries:
            f.write('\n')
            for c in e.comments:
                f.write('#. %s\n' % c)
            if e.refs:
                f.write('#: %s\n' % ' '.join(e.refs))
            flags = []
            if e.fuzzy:
                flags.append('fuzzy')
            if '%' in e.msgid or (e.plural and '%' in e.plural):
                flags.append('c-format')
            if flags:
                f.write('#, %s\n' % ', '.join(flags))
            if e.ctx is not None:
                f.write('msgctxt "%s"\n' % po_escape(e.ctx))
            f.write('msgid "%s"\n' % po_escape(e.msgid))
            if e.plural is not None:
                f.write('msgid_plural "%s"\n' % po_escape(e.plural))
                strs = e.strs or ['', '']
                for i, s in enumerate(strs):
                    f.write('msgstr[%d] "%s"\n' % (i, po_escape(s)))
            else:
                f.write('msgstr "%s"\n' % po_escape(e.strs[0] if e.strs else ''))


def read_po(path):
    entries, header = [], {}
    cur, field, idx = None, None, 0
    fuzzy = False
    raw = {}

    def flush():
        nonlocal cur
        if cur is None:
            return
        e = Entry(raw.get('msgid', ''), raw.get('msgid_plural'), raw.get('msgctxt'))
        e.strs = [raw[k] for k in sorted((k for k in raw if isinstance(k, int)))]
        e.fuzzy = cur.get('fuzzy', False)
        if e.msgid == '' and e.ctx is None:
            for line in (e.strs[0] if e.strs else '').split('\n'):
                if ':' in line:
                    k, v = line.split(':', 1)
                    header[k.strip()] = v.strip()
        else:
            entries.append(e)
        cur = None

    for line in open(path, encoding='utf-8'):
        line = line.rstrip('\n').rstrip('\r')
        s = line.strip()
        if not s:
            continue
        if s.startswith('#'):
            if cur is not None and any(isinstance(k, int) for k in raw):
                flush()
                raw = {}
            if s.startswith('#,') and 'fuzzy' in s:
                fuzzy = True
            continue
        m = re.match(r'(msgctxt|msgid_plural|msgid|msgstr(?:\[(\d+)\])?)\s+"(.*)"$', s)
        if m:
            kw = m.group(1)
            if kw in ('msgctxt', 'msgid') and cur is not None and any(isinstance(k, int) for k in raw):
                flush()
                raw = {}
            if cur is None:
                cur = {'fuzzy': fuzzy}
                fuzzy = False
            if kw.startswith('msgstr'):
                field = int(m.group(2) or 0)
            else:
                field = kw
            raw[field] = po_unescape(m.group(3))
        elif s.startswith('"') and field is not None:
            raw[field] += po_unescape(s[1:-1])
        else:
            raise SystemExit('%s: cannot parse: %s' % (path, line))
    flush()
    return header, entries


def pot_header():
    return ('# ADBuddy interface strings (template).\n'
            '# Generated by tools/i18n.py extract - do not edit; translate lang/<code>.po instead.\n'
            'msgid ""\nmsgstr ""\n'
            '"Project-Id-Version: ADBuddy\\n"\n'
            '"MIME-Version: 1.0\\n"\n'
            '"Content-Type: text/plain; charset=UTF-8\\n"\n'
            '"Content-Transfer-Encoding: 8bit\\n"\n'
            '"Plural-Forms: nplurals=2; plural=n != 1;\\n"\n')


def po_header(code, name):
    return ('# ADBuddy - %s translation.\n'
            '# Edit the msgstr lines; keep %%s / %%d / %%.1f ... in the same order as in msgid.\n'
            'msgid ""\nmsgstr ""\n'
            '"Project-Id-Version: ADBuddy\\n"\n'
            '"Language: %s\\n"\n'
            '"MIME-Version: 1.0\\n"\n'
            '"Content-Type: text/plain; charset=UTF-8\\n"\n'
            '"Content-Transfer-Encoding: 8bit\\n"\n'
            '"Plural-Forms: %s\\n"\n') % (name, code.replace('-', '_'), PLURALS[code])


def lang_names():
    names = {}
    src = open(os.path.join(ROOT, 'src', 'i18n.c'), encoding='utf-8').read()
    for m in re.finditer(r'\{ \{ "([^"]+)",\s*"[^"]*",\s*"([^"]*)"', src):
        names[m.group(1)] = m.group(2)
    return names


def nplurals(code):
    return int(re.match(r'nplurals=(\d+)', PLURALS[code]).group(1))


def merge(code, template, old):
    byKey = {e.key: e for e in old}
    out = []
    n = nplurals(code)
    for t in template:
        e = Entry(t.msgid, t.plural, t.ctx)
        e.refs = []
        o = byKey.get(t.key)
        if o:
            e.strs = list(o.strs)
            e.fuzzy = o.fuzzy
        if e.plural is not None:
            e.strs = (e.strs + [''] * n)[:n]
        else:
            e.strs = (e.strs or [''])[:1]
        out.append(e)
    return out


FMT = re.compile(r'%(?:%|[-+ #0]*(?:\*|\d+)?(?:\.(?:\*|\d+))?(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfFgGcspn])')


def specs(s):
    return [m for m in FMT.findall(s) if m != '%%']


def cmd_extract():
    entries = extract()
    write_po(POT, entries, pot_header())
    print('%d strings -> %s' % (len(entries), os.path.relpath(POT, ROOT)))


def po_files():
    return sorted(f[:-3] for f in os.listdir(LANG) if f.endswith('.po'))


def cmd_update():
    _, template = read_po(POT)
    names = lang_names()
    for code in po_files():
        _, old = read_po(os.path.join(LANG, code + '.po'))
        write_po(os.path.join(LANG, code + '.po'), merge(code, template, old), po_header(code, names.get(code, code)))
    print('updated %d catalogs' % len(po_files()))


def check(strict):
    _, template = read_po(POT)
    tkeys = {e.key for e in template}
    bad = 0
    for code in po_files():
        _, entries = read_po(os.path.join(LANG, code + '.po'))
        keys = {e.key for e in entries}
        missing = tkeys - keys
        untranslated = 0
        for e in entries:
            if e.key not in tkeys:
                print('%s: obsolete entry %r' % (code, e.msgid))
                bad += 1
            if not any(e.strs) or e.fuzzy:
                untranslated += 1
                continue
            if e.plural is not None and len(e.strs) != nplurals(code):
                print('%s: %r has %d forms, expected %d' % (code, e.msgid, len(e.strs), nplurals(code)))
                bad += 1
            want = specs(e.msgid)
            for i, s in enumerate(e.strs):
                if not s:
                    untranslated += 1
                    continue
                got = specs(s)
                ok = got == want
                # the singular form may drop the count ("one file") - but only when no
                # other conversion follows, or that one would read the count
                if not ok and e.plural is not None:
                    w2 = specs(e.plural)
                    ok = got == w2 or (len(want) == 1 and not got and nplurals(code) > 1 and i == 0)
                if not ok:
                    print('%s: printf mismatch in %r: %r has %s, msgid has %s' % (code, e.msgid, s, got, want))
                    bad += 1
        if missing:
            print('%s: %d strings missing (run tools/i18n.py update)' % (code, len(missing)))
            bad += 1
        if untranslated and strict:
            print('%s: %d untranslated' % (code, untranslated))
            bad += 1
    return bad


def cmd_stats():
    _, template = read_po(POT)
    for code in po_files():
        _, entries = read_po(os.path.join(LANG, code + '.po'))
        done = sum(1 for e in entries if all(e.strs) and not e.fuzzy)
        print('%-6s %4d / %d' % (code, done, len(template)))


def cmd_fromtsv(code, path):
    _, template = read_po(POT)
    old = []
    p = os.path.join(LANG, code + '.po')
    if os.path.exists(p):
        _, old = read_po(p)
    entries = merge(code, template, old)
    n = nplurals(code)
    for lineNo, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\n')
        if not line.strip() or line.startswith('#'):
            continue
        parts = line.split('\t')
        try:
            idx = int(parts[0]) - 1
        except ValueError:
            raise SystemExit('%s:%d: no entry number' % (path, lineNo))
        if idx < 0 or idx >= len(entries):
            raise SystemExit('%s:%d: no entry %d' % (path, lineNo, idx + 1))
        e = entries[idx]
        forms = [tsv_unescape(x) for x in parts[1:]]
        if e.plural is None:
            if len(forms) != 1:
                raise SystemExit('%s:%d: entry %d takes one text' % (path, lineNo, idx + 1))
            e.strs = forms
        else:
            if len(forms) == 1:
                forms = forms * n
            if len(forms) != n:
                raise SystemExit('%s:%d: entry %d needs %d plural forms, got %d' % (path, lineNo, idx + 1, n, len(forms)))
            e.strs = forms
        e.fuzzy = False
    write_po(p, entries, po_header(code, lang_names().get(code, code)))


def cmd_totsv(code):
    _, template = read_po(POT)
    _, entries = read_po(os.path.join(LANG, code + '.po'))
    byKey = {e.key: e for e in entries}
    for i, t in enumerate(template, 1):
        e = byKey.get(t.key)
        if e and any(e.strs):
            print('%d\t%s' % (i, '\t'.join(po_escape(s) for s in e.strs)))


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        return 2
    if a[0] == 'extract':
        cmd_extract()
    elif a[0] == 'update':
        cmd_update()
    elif a[0] == 'check':
        bad = check('--strict' in a)
        print('OK' if not bad else '%d problems' % bad)
        return 1 if bad else 0
    elif a[0] == 'stats':
        cmd_stats()
    elif a[0] == 'fromtsv' and len(a) == 3:
        cmd_fromtsv(a[1], a[2])
    elif a[0] == 'totsv' and len(a) == 2:
        cmd_totsv(a[1])
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
