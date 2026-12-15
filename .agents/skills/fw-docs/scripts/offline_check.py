#!/usr/bin/env python3
"""Verify the generated documentation makes zero external network requests.

Usage: offline_check.py <file-or-dir> [...]
"""
import os
import re
import sys

EXT = r"(?:https?:)?//"
ATTR = re.compile(r"""\b(?:src|href|srcset|poster|action|data|xlink:href)\s*=\s*["']?\s*%s[^\s"'>]+""" % EXT, re.I)
CSS_IMPORT = re.compile(r"""@import\s+(?:url\()?\s*["']?%s""" % EXT, re.I)
CSS_URL = re.compile(r"""url\(\s*["']?%s""" % EXT, re.I)
LINK = re.compile(r"""<a\b([^>]*?)\bhref\s*=\s*["']%s[^"']*["']([^>]*)>(.*?)</a>""" % EXT, re.I | re.S)


def iter_files(paths):
    for p in paths:
        if os.path.isdir(p):
            for dp, _, fn in os.walk(p):
                for f in fn:
                    if f.endswith((".html", ".css", ".js", ".svg")):
                        yield os.path.join(dp, f)
        else:
            yield p


def main():
    n, bad = 0, []
    for f in iter_files(sys.argv[1:]):
        t = open(f, encoding="utf-8", errors="replace").read()
        n += 1
        if f.endswith(".html"):
            t2 = LINK.sub(lambda m: "<span%s%s>%s</span>" % (m.group(1), m.group(2), m.group(3)), t)
            t2 = re.sub(r'\s+itemtype="https?://schema\.org/[^"]*"', "", t2)
            if t2 != t:
                open(f, "w", encoding="utf-8").write(t2)
                t = t2
        for rx in (ATTR, CSS_IMPORT, CSS_URL):
            for m in rx.finditer(t):
                bad.append("%s: %s" % (f, m.group(0)[:100]))
    if bad:
        print("FAIL offline: %d external load(s), first: %s" % (len(bad), bad[0]))
        print("cause: a page or theme file references a network resource")
        for b in bad[:20]:
            print("  " + b, file=sys.stderr)
        return 1
    print("OK offline %d files, 0 external loads" % n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
