"""Documented-function extraction for the API reference page.

Only C/C++ functions with a Doxygen-style documentation comment immediately above
the declaration or definition are extracted: ``/** ... */``, ``/*! ... */``,
``///`` and ``//!``. Plain ``/* */`` and ``//`` comments are skipped.
"""
import os
import re

_TAG = re.compile(r"^\s*[@\\](\w+)(?:\[[\w, ]*\])?\s*(.*)$")
_C_CONTROL = {"if", "for", "while", "switch", "return", "sizeof", "typeof", "defined", "else"}


def doc_comment_before(text, offset):
    """Return Doxygen comment immediately before ``offset`` in ``text``, or None."""
    i = offset
    while i > 0 and text[i - 1] in (" ", "\t", "\r", "\n"):
        i -= 1
    if i >= 2 and text[i - 2:i] == "*/":
        start = text.rfind("/*", 0, i - 2)
        if start >= 0 and text[start:start + 3] in ("/**", "/*!") and not text.startswith("/**/", start):
            return text[start:i], start
        return None
    lines = []
    j = i
    while j > 0:
        ls = text.rfind("\n", 0, j) + 1
        line = text[ls:j].strip()
        if line.startswith(("///", "//!")):
            lines.append(line)
            j = ls - 1
            while j > 0 and text[j - 1] in (" ", "\t", "\r"):
                j -= 1
            if ls == 0:
                break
        else:
            break
    if lines:
        return "\n".join(reversed(lines)), j
    return None


def parse_doc(raw):
    """Parse a Doxygen comment into brief, details, params, returns, retvals, and notes."""
    lines = []
    if raw.startswith(("/**", "/*!")):
        body = raw[3:-2] if raw.endswith("*/") else raw[3:]
        for ln in body.split("\n"):
            lines.append(re.sub(r"^\s*\*(?!/)\s?", "", ln.rstrip()).strip("\r"))
    else:
        for ln in raw.split("\n"):
            lines.append(re.sub(r"^\s*//[/!]<?\s?", "", ln).rstrip())

    while lines and not lines[0].strip(" *-=/"):
        lines.pop(0)
    while lines and not lines[-1].strip(" *-=/"):
        lines.pop()

    d = {"brief": "", "details": "", "params": [], "returns": [], "retvals": [], "notes": []}
    cur, cur_key = None, None
    free = []

    for ln in lines:
        m = _TAG.match(ln)
        if m:
            tag, rest = m.group(1).lower(), m.group(2).strip()
            cur, cur_key = None, None
            if tag in ("brief", "short"):
                d["brief"] = rest
                cur = "brief"
            elif tag in ("param", "tparam"):
                parts = rest.split(None, 1)
                if parts:
                    d["params"].append((parts[0].strip("*:&"), parts[1] if len(parts) > 1 else ""))
                    cur, cur_key = "params", len(d["params"]) - 1
            elif tag in ("return", "returns", "result"):
                d["returns"].append(rest)
                cur = "returns"
            elif tag == "retval":
                parts = rest.split(None, 1)
                if parts:
                    d["retvals"].append((parts[0], parts[1] if len(parts) > 1 else ""))
                    cur, cur_key = "retvals", len(d["retvals"]) - 1
            elif tag in ("note", "warning", "attention", "remark", "remarks"):
                d["notes"].append(rest)
                cur = "notes"
            elif tag in ("details", "detail"):
                free.append(rest)
                cur = "free"
        elif not ln.strip():
            cur = None
            if free and free[-1] != "":
                free.append("")
        elif cur == "brief":
            d["brief"] = (d["brief"] + " " + ln.strip()).strip()
        elif cur == "params":
            n, t = d["params"][cur_key]
            d["params"][cur_key] = (n, (t + " " + ln.strip()).strip())
        elif cur == "returns":
            d["returns"][-1] = (d["returns"][-1] + " " + ln.strip()).strip()
        elif cur == "retvals":
            v, t = d["retvals"][cur_key]
            d["retvals"][cur_key] = (v, (t + " " + ln.strip()).strip())
        elif cur == "notes":
            d["notes"][-1] = (d["notes"][-1] + " " + ln.strip()).strip()
        else:
            free.append(ln.strip())

    txt = "\n".join(free).strip()
    if not d["brief"] and txt:
        para = txt.split("\n\n", 1)[0]
        m = re.match(r"^(.*?\.)(?:\s|$)", para.replace("\n", " "))
        if m:
            d["brief"] = m.group(1).strip()
            txt = txt[len(d["brief"]):].lstrip(" \n.")
        else:
            d["brief"] = para.replace("\n", " ").strip()
            txt = txt[len(para):].lstrip(" \n")
    d["details"] = txt
    return d


def _line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def _strip_comments(sig):
    sig = re.sub(r"/\*.*?\*/", "", sig, flags=re.S)
    sig = re.sub(r"//[^\n]*", "", sig)
    return " ".join(sig.split())


def extract_files(repo, files):
    """Return sorted list of documented function dicts across ``files`` (repo-relative paths)."""
    fn_re = re.compile(
        r"(?:^|\n)[ \t]*"
        r"((?:(?:static|inline|extern|const|volatile|ALWAYS_INLINE|IRAM_ATTR|__attribute__\s*\(\([^)]*\)\))\s+)*"
        r"[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*\(([^;{}]*)\))"
        r"\s*(\{|;)",
        re.M,
    )
    items = []
    seen = {}
    for rel in sorted(files):
        full = os.path.join(repo, rel)
        try:
            text = open(full, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        for m in fn_re.finditer(text):
            name = m.group(2)
            if name in _C_CONTROL or name.isupper():
                continue
            sig_start = m.start(1)
            doc = doc_comment_before(text, sig_start)
            if not doc:
                continue
            raw_doc, doc_off = doc
            parsed = parse_doc(raw_doc)
            sig = _strip_comments(m.group(1))
            is_def = m.group(4) == "{"
            line = _line_of(text, sig_start)
            rec = {
                "name": name,
                "sig": sig,
                "repo_file": rel,
                "line": line,
                "is_header": rel.endswith((".h", ".hpp")),
                "defined_in": "",
                **parsed,
            }
            prev = seen.get(name)
            if prev is None:
                seen[name] = len(items)
                items.append(rec)
            elif prev is not None and not is_def and items[prev]["defined_in"] == "":
                # Header declaration overrides plain definition comment
                rec["defined_in"] = "%s:%d" % (items[prev]["repo_file"], items[prev]["line"])
                items[prev] = rec
            elif is_def and items[prev]["is_header"] and not items[prev]["defined_in"]:
                items[prev]["defined_in"] = "%s:%d" % (rel, line)
    return sorted(items, key=lambda x: (x["repo_file"], x["line"]))
