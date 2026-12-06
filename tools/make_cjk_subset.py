#!/usr/bin/env python3
"""Rebuilds assets/NotoSansCJK-UI-Subset.otf (development only).

The subset holds just the Chinese / Japanese / Korean characters used by the
interface (lang/ja.po, ko.po, zh-CN.po, zh-TW.po and the language names in
src/i18n.c), so those languages read correctly even on computers without a CJK
font. File names still use the system's CJK fonts when there are any.

  pip install fonttools
  tools/make_cjk_subset.py path/to/NotoSansCJKsc-Regular.otf

The source font is the Pan-CJK OTF from https://github.com/notofonts/noto-cjk
(Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf, SIL OFL 1.1). Its 'locl'
feature keeps the Japanese / Traditional Chinese / Korean glyph forms.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'NotoSansCJK-UI-Subset.otf')


def is_cjk(c):
    o = ord(c)
    return (0x2E80 <= o <= 0x2FDF or 0x3000 <= o <= 0x30FF or 0x3100 <= o <= 0x31FF or
            0x3400 <= o <= 0x4DBF or 0x4E00 <= o <= 0x9FFF or 0xAC00 <= o <= 0xD7AF or
            0x1100 <= o <= 0x11FF or 0x3130 <= o <= 0x318F or 0xF900 <= o <= 0xFAFF or
            0xFE30 <= o <= 0xFE4F or 0xFF00 <= o <= 0xFFEF)


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    chars = set()
    for name in ('ja.po', 'ko.po', 'zh-CN.po', 'zh-TW.po'):
        p = os.path.join(ROOT, 'lang', name)
        if os.path.exists(p):
            for line in open(p, encoding='utf-8'):
                if line.startswith('msgstr'):
                    chars.update(c for c in line if is_cjk(c))
    chars.update(c for c in open(os.path.join(ROOT, 'src', 'i18n.c'), encoding='utf-8').read() if is_cjk(c))
    # common punctuation and full-width forms
    chars.update('、。，．：；？！「」『』（）【】〈〉《》・ー～…　')
    unicodes = ','.join('U+%04X' % ord(c) for c in sorted(chars))
    subprocess.check_call(['pyftsubset', sys.argv[1], '--unicodes=' + unicodes, '--layout-features=*',
                           '--no-hinting', '--desubroutinize', '--name-IDs=*', '--output-file=' + OUT])
    print('%d characters -> %s (%d bytes)' % (len(chars), os.path.relpath(OUT, ROOT), os.path.getsize(OUT)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
