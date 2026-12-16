"""Documented-function extraction using Doxygen XML (with pure-Python fallback).

Only C/C++ functions with a Doxygen-style documentation comment immediately above
the declaration or definition are extracted: ``/** ... */``, ``/*! ... */``,
``///`` and ``//!``. Plain ``/* */`` and ``//`` comments are skipped.
"""
import os
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

_TAG = re.compile(r"^\s*[@\\](\w+)(?:\[[\w, ]*\])?\s*(.*)$")
_C_CONTROL = {"if", "for", "while", "switch", "return", "sizeof", "typeof", "defined", "else"}


def _xml_text(elem):
    """Extract clean normalized plain text from a Doxygen XML element."""
    if elem is None:
        return ""
    parts = []
    for txt in elem.itertext():
        parts.append(txt)
    return " ".join("".join(parts).split())


def _parse_doxygen_xml_dir(repo, xml_dir):
    """Parse Doxygen XML files in ``xml_dir`` into sorted function card records."""
    items = []
    seen = {}
    if not os.path.isdir(xml_dir):
        return items

    for fn in sorted(os.listdir(xml_dir)):
        if not fn.endswith(".xml") or fn == "index.xml":
            continue
        path = os.path.join(xml_dir, fn)
        try:
            root = ET.parse(path).getroot()
        except ET.ParseError:
            continue

        for m in root.findall(".//memberdef[@kind='function']"):
            brief = _xml_text(m.find("briefdescription"))
            detail_el = m.find("detaileddescription")

            params = []
            returns = []
            retvals = []
            notes = []
            detail_paras = []

            if detail_el is not None:
                for para in detail_el.findall("para"):
                    # Direct parameterlist / simplesect children inside <para>
                    for plist in para.findall("parameterlist"):
                        kind = plist.attrib.get("kind", "")
                        if kind == "param":
                            for item in plist.findall("parameteritem"):
                                names = [_xml_text(n) for n in item.findall(".//parametername")]
                                desc = _xml_text(item.find("parameterdescription"))
                                for nm in names:
                                    params.append((nm, desc))
                        elif kind == "retval":
                            for item in plist.findall("parameteritem"):
                                names = [_xml_text(n) for n in item.findall(".//parametername")]
                                desc = _xml_text(item.find("parameterdescription"))
                                for nm in names:
                                    retvals.append((nm, desc))

                    for ssec in para.findall("simplesect"):
                        sk = ssec.attrib.get("kind", "")
                        stxt = _xml_text(ssec)
                        if sk == "return":
                            if stxt:
                                returns.append(stxt)
                        elif sk in ("note", "warning", "attention", "remark"):
                            if stxt:
                                notes.append(stxt)

                    # Free paragraph text outside parameterlist/simplesect
                    cloned = []
                    if para.text and para.text.strip():
                        cloned.append(para.text.strip())
                    for child in para:
                        if child.tag not in ("parameterlist", "simplesect"):
                            ct = _xml_text(child)
                            if ct:
                                cloned.append(ct)
                        if child.tail and child.tail.strip():
                            cloned.append(child.tail.strip())
                    joined = " ".join(cloned).strip()
                    if joined:
                        detail_paras.append(joined)

            # Skip undocumented members even if EXTRACT_STATIC pulled something
            if not (brief or detail_paras or params or returns or retvals or notes):
                continue

            name = _xml_text(m.find("name"))
            rtype = _xml_text(m.find("type"))
            args = _xml_text(m.find("argsstring")) or "()"
            sig = " ".join(f"{rtype} {name}{args}".split())

            loc = m.find("location")
            if loc is None:
                continue
            decl_file = loc.attrib.get("file", "")
            decl_line = int(loc.attrib.get("line", "0") or 0)
            body_file = loc.attrib.get("bodyfile", "")
            body_start = int(loc.attrib.get("bodystart", "0") or 0)

            rel_decl = os.path.relpath(decl_file, repo) if decl_file.startswith(repo) else decl_file
            rel_body = os.path.relpath(body_file, repo) if body_file.startswith(repo) else body_file
            defined_in = ""
            if rel_body and body_start and (rel_body != rel_decl or body_start != decl_line):
                defined_in = f"{rel_body}:{body_start}"

            key = (name, sig)
            rec = {
                "name": name,
                "sig": sig,
                "repo_file": rel_decl,
                "line": decl_line,
                "is_header": rel_decl.endswith((".h", ".hpp")),
                "defined_in": defined_in,
                "brief": brief,
                "details": "\n\n".join(detail_paras),
                "params": params,
                "returns": returns,
                "retvals": retvals,
                "notes": notes,
            }
            if key not in seen:
                seen[key] = len(items)
                items.append(rec)
            else:
                prev = items[seen[key]]
                if not prev["is_header"] and rec["is_header"]:
                    if not rec["defined_in"] and prev["repo_file"]:
                        rec["defined_in"] = f"{prev['repo_file']}:{prev['line']}"
                    items[seen[key]] = rec
                elif not prev["defined_in"] and rec["defined_in"]:
                    prev["defined_in"] = rec["defined_in"]

    return sorted(items, key=lambda x: (x["repo_file"], x["line"], x["name"]))


def extract_with_doxygen(repo, files, work_dir=None):
    """Extract documented C/C++ functions by invoking Doxygen XML output."""
    doxygen_bin = shutil.which("doxygen")
    if not doxygen_bin or not files:
        return None

    abs_inputs = [os.path.join(repo, rel) for rel in sorted(files) if os.path.isfile(os.path.join(repo, rel))]
    if not abs_inputs:
        return []

    tmp_dir = None
    try:
        if work_dir:
            dox_root = os.path.join(work_dir, "doxygen")
            os.makedirs(dox_root, exist_ok=True)
        else:
            tmp_dir = tempfile.mkdtemp(prefix="fw-docs-doxygen-")
            dox_root = tmp_dir
        xml_dir = os.path.join(dox_root, "xml")
        if os.path.isdir(xml_dir):
            shutil.rmtree(xml_dir)

        doxyfile = os.path.join(dox_root, "Doxyfile")
        quoted_inputs = " \\\n  ".join('"%s"' % p for p in abs_inputs)
        cfg = f"""PROJECT_NAME           = "ESP32-S31 Zephyr Firmware"
OUTPUT_DIRECTORY       = "{dox_root}"
INPUT                  = {quoted_inputs}
EXTRACT_ALL            = NO
EXTRACT_PRIVATE        = NO
EXTRACT_STATIC         = YES
HIDE_UNDOC_MEMBERS     = YES
GENERATE_HTML          = NO
GENERATE_LATEX         = NO
GENERATE_XML           = YES
XML_OUTPUT             = xml
ENABLE_PREPROCESSING   = YES
MACRO_EXPANSION        = NO
QUIET                  = YES
WARNINGS               = NO
WARN_IF_UNDOCUMENTED   = NO
WARN_IF_DOC_ERROR      = NO
"""
        with open(doxyfile, "w", encoding="utf-8") as fh:
            fh.write(cfg)

        subprocess.run([doxygen_bin, doxyfile], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return _parse_doxygen_xml_dir(repo, xml_dir)
    except Exception:
        return None
    finally:
        if tmp_dir:
            shutil.rmtree(tmp_dir, ignore_errors=True)


# --------------------------------------------------------------------------- fallback regex parser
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


def extract_files(repo, files, work_dir=None):
    """Return sorted list of documented function dicts across ``files`` (repo-relative paths)."""
    dox = extract_with_doxygen(repo, files, work_dir=work_dir)
    if dox is not None:
        return dox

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
            raw_doc, _ = doc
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
            elif not is_def and items[prev]["defined_in"] == "":
                rec["defined_in"] = "%s:%d" % (items[prev]["repo_file"], items[prev]["line"])
                items[prev] = rec
            elif is_def and items[prev]["is_header"] and not items[prev]["defined_in"]:
                items[prev]["defined_in"] = "%s:%d" % (rel, line)
    return sorted(items, key=lambda x: (x["repo_file"], x["line"]))
