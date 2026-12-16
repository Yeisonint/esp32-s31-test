"""C/C++ function and type-glossary extraction using Doxygen XML + header fallback.

Extracts all functions (including static helpers and multiple main() entry points
across HP/LP domains), their C source bodies, application-defined structs/enums,
and referenced Zephyr RTOS / LVGL type definitions.
"""
import os
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

_TAG = re.compile(r"^\s*[@\\](\w+)(?:\[[\w, ]*\])?\s*(.*)$")
_C_CONTROL = {"if", "for", "while", "switch", "return", "sizeof", "typeof", "defined", "else"}
_PRIMITIVE_TYPEDEFS = {
    "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "size_t", "ssize_t", "ptrdiff_t", "uintptr_t", "intptr_t",
    "time_t", "off_t", "wchar_t", "bool_t", "va_list",
}
_EXT_HEADER_ROOTS = (
    ("Zephyr RTOS", "zephyr/include/zephyr"),
    ("LVGL", "modules/lib/gui/lvgl/include/lvgl"),
    ("LVGL", "modules/lib/gui/lvgl/src"),
)


def _norm_rel(path, repo):
    """Return repo-relative POSIX path when inside ``repo``."""
    if not path:
        return ""
    abs_p = os.path.abspath(path)
    abs_r = os.path.abspath(repo)
    if abs_p == abs_r or abs_p.startswith(abs_r + os.sep):
        return os.path.relpath(abs_p, abs_r).replace(os.sep, "/")
    return path.replace(os.sep, "/")


def _classify_repo_file(rel_path):
    """Return ``(app, domain, core)`` metadata for a repo-relative file path."""
    norm = rel_path.replace("\\", "/")
    parts = norm.split("/")
    if len(parts) >= 2 and parts[0] == "apps":
        app = parts[1]
        if app == "common":
            return "common", "apps/common", "Shared"
        if "remote" in parts[2:]:
            return app, f"apps/{app}/remote", "LP Core"
        return app, f"apps/{app}", "HP Core"
    return "other", os.path.dirname(norm) or ".", "HP Core"


def _slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def _xml_text(elem):
    """Extract clean normalized plain text from a Doxygen XML element."""
    if elem is None:
        return ""
    parts = [txt for txt in elem.itertext()]
    return " ".join("".join(parts).split())


def _find_matching_brace(text, open_pos):
    """Return index of matching ``}`` for ``{`` at ``open_pos``, or -1."""
    depth = 0
    i = open_pos
    n = len(text)
    in_str = None
    while i < n:
        ch = text[i]
        if in_str:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == in_str:
                in_str = None
            i += 1
            continue
        if ch in ('"', "'"):
            in_str = ch
        elif ch == "/" and i + 1 < n:
            if text[i + 1] == "/":
                nl = text.find("\n", i + 2)
                i = n if nl < 0 else nl + 1
                continue
            if text[i + 1] == "*":
                end = text.find("*/", i + 2)
                i = n if end < 0 else end + 2
                continue
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def _read_source_span(repo, rel_file, start_line, end_line=0, max_lines=160):
    """Read exact C source lines from ``rel_file``, expanding tabs to 4 spaces."""
    if not rel_file or start_line <= 0:
        return "", start_line, end_line
    full = os.path.join(repo, rel_file)
    try:
        raw = open(full, encoding="utf-8", errors="replace").read()
    except OSError:
        return "", start_line, end_line

    lines = raw.splitlines()
    if start_line > len(lines):
        return "", start_line, end_line

    if end_line < start_line:
        # Locate opening brace from start_line and balance braces to end of block
        offsets = [0]
        for ln in lines:
            offsets.append(offsets[-1] + len(ln) + 1)
        pos = raw.find("{", offsets[start_line - 1])
        if pos >= 0:
            close_pos = _find_matching_brace(raw, pos)
            if close_pos >= 0:
                end_line = raw.count("\n", 0, close_pos) + 1
        if end_line < start_line:
            end_line = min(len(lines), start_line + 15)

    end_line = min(len(lines), end_line)
    snippet = [ln.replace("\t", "    ") for ln in lines[start_line - 1:end_line]]
    if max_lines and len(snippet) > max_lines:
        half = max_lines - 2
        snippet = snippet[:half] + ["    /* ... (%d more lines) ... */" % (len(snippet) - half)]
    return "\n".join(snippet), start_line, end_line


def _parse_doc_fields(m):
    """Extract brief, details, params, returns, retvals, and notes from a Doxygen memberdef."""
    brief = _xml_text(m.find("briefdescription"))
    detail_el = m.find("detaileddescription")

    params = []
    returns = []
    retvals = []
    notes = []
    detail_paras = []

    if detail_el is not None:
        for para in detail_el.findall("para"):
            for plist in para.findall("parameterlist"):
                kind = plist.attrib.get("kind", "")
                for item in plist.findall("parameteritem"):
                    names = [_xml_text(n) for n in item.findall(".//parametername")]
                    desc = _xml_text(item.find("parameterdescription"))
                    for nm in names:
                        if kind == "param":
                            params.append((nm, desc))
                        elif kind == "retval":
                            retvals.append((nm, desc))

            for ssec in para.findall("simplesect"):
                sk = ssec.attrib.get("kind", "")
                stxt = _xml_text(ssec)
                if not stxt:
                    continue
                if sk == "return":
                    returns.append(stxt)
                elif sk in ("note", "warning", "attention", "remark"):
                    notes.append(stxt)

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

    return {
        "brief": brief,
        "details": "\n\n".join(detail_paras),
        "params": params,
        "returns": returns,
        "retvals": retvals,
        "notes": notes,
    }


def _merge_param_specs(param_specs, doc_params):
    """Merge signature parameter types/names with Doxygen @param descriptions."""
    desc_map = {}
    for nm, desc in doc_params:
        if nm:
            desc_map[nm] = desc
    merged = []
    used = set()
    for sp in param_specs:
        nm = sp.get("name", "")
        tp = sp.get("type", "")
        arr = sp.get("array", "")
        desc = desc_map.get(nm, "")
        if nm:
            used.add(nm)
        merged.append({"name": nm, "type": (tp + arr).strip(), "desc": desc})
    if not merged and doc_params:
        for nm, desc in doc_params:
            merged.append({"name": nm, "type": "", "desc": desc})
    return merged


def _merge_fn_records(prev, rec):
    """Combine header declaration and source definition records for the same symbol."""
    base = dict(rec if (not prev["is_header"] and rec["is_header"]) else prev)
    other = prev if base is rec else rec

    for k in ("brief", "details"):
        if not base[k] and other[k]:
            base[k] = other[k]
    for k in ("params", "returns", "retvals", "notes"):
        if not base[k] and other[k]:
            base[k] = other[k]
    if not base["param_specs"] and other["param_specs"]:
        base["param_specs"] = other["param_specs"]

    # Always prefer actual implementation body coordinates & source snippet
    if not base["source"] and other["source"]:
        base["body_file"] = other["body_file"]
        base["body_start"] = other["body_start"]
        base["body_end"] = other["body_end"]
        base["source"] = other["source"]
    if base["is_header"] and not base["defined_in"]:
        if other["body_file"] and other["body_start"]:
            base["defined_in"] = f"{other['body_file']}:{other['body_start']}"
        elif not other["is_header"] and other["repo_file"]:
            base["defined_in"] = f"{other['repo_file']}:{other['line']}"

    base["param_items"] = _merge_param_specs(base["param_specs"], base["params"])
    return base


def _parse_doxygen_xml_dir(repo, xml_dir):
    """Parse Doxygen XML files into ``(functions, app_types)``."""
    fn_items = []
    fn_seen = {}
    type_items = []
    type_seen = set()

    if not os.path.isdir(xml_dir):
        return fn_items, type_items

    for fn in sorted(os.listdir(xml_dir)):
        if not fn.endswith(".xml") or fn == "index.xml":
            continue
        path = os.path.join(xml_dir, fn)
        try:
            root = ET.parse(path).getroot()
        except ET.ParseError:
            continue

        # 1. Functions
        for m in root.findall(".//memberdef[@kind='function']"):
            name = _xml_text(m.find("name"))
            if not name or name in _C_CONTROL or name.startswith("__") or name.isupper():
                continue

            loc = m.find("location")
            if loc is None:
                continue
            rel_decl = _norm_rel(loc.attrib.get("file", ""), repo)
            if not rel_decl.startswith("apps/") or rel_decl.endswith("docs_bundle.h"):
                continue

            decl_line = int(loc.attrib.get("line", "0") or 0)
            rel_body = _norm_rel(loc.attrib.get("bodyfile", ""), repo)
            body_start = int(loc.attrib.get("bodystart", "0") or 0)
            body_end = int(loc.attrib.get("bodyend", "0") or 0)
            if not rel_body and not rel_decl.endswith((".h", ".hpp")):
                rel_body = rel_decl
                body_start = body_start or decl_line

            rtype = _xml_text(m.find("type"))
            args = _xml_text(m.find("argsstring")) or "()"
            is_static = m.attrib.get("static", "no") == "yes"
            prefix = "static " if (is_static and not rtype.startswith("static ")) else ""
            sig = " ".join(f"{prefix}{rtype} {name}{args}".split())

            param_specs = []
            for p in m.findall("param"):
                ptype = _xml_text(p.find("type"))
                pname = _xml_text(p.find("declname")) or _xml_text(p.find("defname"))
                parr = _xml_text(p.find("array"))
                if ptype == "void" and not pname:
                    continue
                if ptype or pname:
                    param_specs.append({"type": ptype, "name": pname, "array": parr})

            doc = _parse_doc_fields(m)
            source, b_start, b_end = _read_source_span(repo, rel_body, body_start, body_end, max_lines=220)
            defined_in = ""
            if rel_body and b_start and (rel_body != rel_decl or b_start != decl_line):
                defined_in = f"{rel_body}:{b_start}"

            app, domain, core = _classify_repo_file(rel_decl)
            rec = {
                "name": name,
                "sig": sig,
                "return_type": rtype,
                "param_specs": param_specs,
                "param_items": _merge_param_specs(param_specs, doc["params"]),
                "repo_file": rel_decl,
                "line": decl_line,
                "is_header": rel_decl.endswith((".h", ".hpp")),
                "is_static": is_static,
                "app": app,
                "domain": domain,
                "core": core,
                "defined_in": defined_in,
                "body_file": rel_body,
                "body_start": b_start,
                "body_end": b_end,
                "source": source,
                **doc,
            }
            key = ("static", rel_decl, name, decl_line) if is_static else ("extern", domain, name)
            if key not in fn_seen:
                fn_seen[key] = len(fn_items)
                fn_items.append(rec)
            else:
                idx = fn_seen[key]
                fn_items[idx] = _merge_fn_records(fn_items[idx], rec)

        # 2. App-defined structs / unions
        for c in root.findall(".//compounddef"):
            ckind = c.attrib.get("kind", "")
            if ckind not in ("struct", "union"):
                continue
            loc = c.find("location")
            if loc is None:
                continue
            rel_file = _norm_rel(loc.attrib.get("file", ""), repo)
            if not rel_file.startswith("apps/") or rel_file.endswith("docs_bundle.h"):
                continue
            cname = _xml_text(c.find("compoundname"))
            if not cname or (ckind, cname) in type_seen:
                continue
            type_seen.add((ckind, cname))
            line = int(loc.attrib.get("line", "0") or 0)
            b_start = int(loc.attrib.get("bodystart", "0") or 0) or line
            b_end = int(loc.attrib.get("bodyend", "0") or 0)
            fields = []
            for var in c.findall(".//memberdef[@kind='variable']"):
                vname = _xml_text(var.find("name"))
                vtype = _xml_text(var.find("type"))
                varr = _xml_text(var.find("argsstring"))
                vdesc = _xml_text(var.find("briefdescription")) or _xml_text(var.find("detaileddescription"))
                fields.append({
                    "name": vname,
                    "type": f"{vtype}{varr}".strip(),
                    "desc": vdesc,
                })
            src, _, _ = _read_source_span(repo, rel_file, b_start, b_end, max_lines=80)
            app, domain, _ = _classify_repo_file(rel_file)
            type_items.append({
                "id": "type-" + _slug(cname),
                "name": cname,
                "display_name": f"{ckind} {cname}",
                "kind": ckind,
                "origin": app,
                "origin_group": "app",
                "repo_file": rel_file,
                "line": line,
                "brief": _xml_text(c.find("briefdescription")) or _xml_text(c.find("detaileddescription")),
                "fields": fields,
                "underlying": "",
                "source": src,
                "truncated_fields": 0,
                "used_by": [],
            })

        # 3. File-level enums and typedefs in apps/
        for m in root.findall(".//memberdef"):
            mkind = m.attrib.get("kind", "")
            if mkind not in ("enum", "typedef"):
                continue
            loc = m.find("location")
            if loc is None:
                continue
            rel_file = _norm_rel(loc.attrib.get("file", ""), repo)
            if not rel_file.startswith("apps/") or rel_file.endswith("docs_bundle.h"):
                continue
            mname = _xml_text(m.find("name"))
            if not mname or (mkind, mname) in type_seen:
                continue
            type_seen.add((mkind, mname))
            line = int(loc.attrib.get("line", "0") or 0)
            b_start = int(loc.attrib.get("bodystart", "0") or 0) or line
            b_end = int(loc.attrib.get("bodyend", "0") or 0)
            fields = []
            if mkind == "enum":
                for ev in m.findall("enumvalue"):
                    fields.append({
                        "name": _xml_text(ev.find("name")),
                        "type": _xml_text(ev.find("initializer")).lstrip("= ").strip(),
                        "desc": _xml_text(ev.find("briefdescription")) or _xml_text(ev.find("detaileddescription")),
                    })
            underlying = _xml_text(m.find("type")) if mkind == "typedef" else ""
            src, _, _ = _read_source_span(repo, rel_file, b_start, b_end, max_lines=60)
            app, _, _ = _classify_repo_file(rel_file)
            type_items.append({
                "id": "type-" + _slug(mname),
                "name": mname,
                "display_name": f"enum {mname}" if mkind == "enum" else mname,
                "kind": mkind,
                "origin": app,
                "origin_group": "app",
                "repo_file": rel_file,
                "line": line,
                "brief": _xml_text(m.find("briefdescription")) or _xml_text(m.find("detaileddescription")),
                "fields": fields,
                "underlying": underlying,
                "source": src,
                "truncated_fields": 0,
                "used_by": [],
            })

    # Assign stable unique IDs and sort functions by app -> file -> line
    used_ids = {}
    fn_items.sort(key=lambda x: (x["app"], x["domain"], x["repo_file"], x["line"], x["name"]))
    for it in fn_items:
        base_id = "fn-" + _slug(f"{it['app']}-{os.path.basename(it['repo_file'])}-{it['name']}")
        if base_id in used_ids:
            uid = f"{base_id}-{it['line']}"
        else:
            uid = base_id
        used_ids[uid] = True
        it["id"] = uid

    return fn_items, type_items


def extract_with_doxygen(repo, files, work_dir=None):
    """Extract functions and app types by invoking Doxygen XML output."""
    doxygen_bin = shutil.which("doxygen")
    if not doxygen_bin or not files:
        return None

    abs_inputs = [
        os.path.join(repo, rel) for rel in sorted(files)
        if os.path.isfile(os.path.join(repo, rel)) and not rel.endswith("docs_bundle.h")
    ]
    if not abs_inputs:
        return [], []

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
EXTRACT_ALL            = YES
EXTRACT_PRIVATE        = NO
EXTRACT_STATIC         = YES
HIDE_UNDOC_MEMBERS     = NO
GENERATE_HTML          = NO
GENERATE_LATEX         = NO
GENERATE_XML           = YES
XML_OUTPUT             = xml
ENABLE_PREPROCESSING   = YES
MACRO_EXPANSION        = YES
EXPAND_ONLY_PREDEF     = YES
PREDEFINED             = "__attribute__(x)=" \\
                         "K_SEM_DEFINE(a,b,c)=" \\
                         "K_MUTEX_DEFINE(a)=" \\
                         "K_THREAD_DEFINE(a,b,c,d,e,f,g,h,i)=" \\
                         "INPUT_CALLBACK_DEFINE(a,b,c)=" \\
                         "SYS_INIT(a,b,c)=" \\
                         "BUILD_ASSERT(a,b)=" \\
                         "ARG_UNUSED(x)="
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


# --------------------------------------------------------------------------- external type resolver
def _collect_type_refs(text):
    """Return ordered list of ``(kind, name, display)`` type tokens referenced in C text."""
    refs = []
    seen = set()
    if not text:
        return refs
    for m in re.finditer(r"\b(struct|enum|union)\s+([A-Za-z_]\w*)", text):
        kind, name = m.group(1), m.group(2)
        if (kind, name) not in seen:
            seen.add((kind, name))
            refs.append((kind, name, f"{kind} {name}"))
    for m in re.finditer(r"\b([A-Za-z_]\w*_t)\b", text):
        name = m.group(1)
        if name in _PRIMITIVE_TYPEDEFS:
            continue
        if ("typedef", name) not in seen:
            seen.add(("typedef", name))
            refs.append(("typedef", name, name))
    return refs


def _comment_brief_before(text, offset):
    """Extract a concise one-sentence brief from a C doc comment immediately before ``offset``."""
    i = offset
    while i > 0 and text[i - 1] in (" ", "\t", "\r", "\n"):
        i -= 1
    if i < 2 or text[i - 2:i] != "*/":
        return ""
    start = text.rfind("/*", 0, i - 2)
    if start < 0:
        return ""
    raw = text[start + 2:i - 2].lstrip("*!")
    cleaned = []
    for ln in raw.splitlines():
        s = re.sub(r"^\s*\*?\s?", "", ln).strip()
        if not s:
            if cleaned:
                break
            continue
        if s.startswith(("@", "\\")):
            if s.startswith(("@brief", "\\brief")):
                s = s.split(None, 1)[1] if len(s.split(None, 1)) > 1 else ""
            else:
                if cleaned:
                    break
                continue
        cleaned.append(s)
    txt = " ".join(cleaned).strip()
    if not txt:
        return ""
    m = re.match(r"^(.*?\.)(?:\s|$)", txt)
    brief = m.group(1).strip() if m else txt
    return brief[:157] + "..." if len(brief) > 160 else brief


def _split_top_level_decls(body):
    """Split a struct/union body at top-level semicolons, respecting nested braces/comments."""
    items = []
    buf = []
    depth = 0
    i = 0
    n = len(body)
    while i < n:
        ch = body[i]
        if ch == "/" and i + 1 < n and body[i + 1] == "*":
            end = body.find("*/", i + 2)
            end = n if end < 0 else end + 2
            buf.append(body[i:end])
            i = end
            continue
        if ch == "/" and i + 1 < n and body[i + 1] == "/":
            nl = body.find("\n", i + 2)
            end = n if nl < 0 else nl + 1
            buf.append(body[i:end])
            i = end
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth = max(0, depth - 1)
        elif ch == ";" and depth == 0:
            chunk = "".join(buf).strip()
            if chunk:
                items.append(chunk)
            buf = []
            i += 1
            continue
        buf.append(ch)
        i += 1
    return items


def _clean_comment_text(raw):
    raw = re.sub(r"^/\*+<?\s*|\*/$", "", raw.strip())
    raw = re.sub(r"^//[/!]?<?\s*", "", raw.strip())
    lines = [re.sub(r"^\s*\*?\s?", "", ln).strip() for ln in raw.splitlines()]
    txt = " ".join(ln for ln in lines if ln and not ln.startswith(("@", "\\")))
    return txt[:137] + "..." if len(txt) > 140 else txt


def _parse_struct_body(body):
    """Parse top-level struct/union members into ``[{"name", "type", "desc"}]``."""
    fields = []
    for raw_decl in _split_top_level_decls(body):
        # Extract trailing or leading doc comment
        desc = ""
        m_post = re.search(r"/\*[!<*]*\s*(.*?)\s*\*/\s*$", raw_decl, re.S)
        if m_post:
            desc = _clean_comment_text(m_post.group(0))
        else:
            m_pre = re.match(r"^\s*/\*.*?\*/", raw_decl, re.S)
            if m_pre:
                desc = _clean_comment_text(m_pre.group(0))
        code = re.sub(r"/\*.*?\*/", "", raw_decl, flags=re.S)
        code = re.sub(r"//[^\n]*", "", code)
        code = " ".join(code.split())
        if not code:
            continue
        # Handle nested anonymous/named struct/union summary cleanly
        if "{" in code:
            m_tail = re.search(r"\}\s*([A-Za-z_]\w*(?:\[[^\]]*\])?)\s*$", code)
            kind_m = re.match(r"^(struct|union)\b", code)
            kind_lbl = kind_m.group(1) if kind_m else "block"
            fname = m_tail.group(1) if m_tail else f"({kind_lbl})"
            fields.append({"name": fname, "type": f"{kind_lbl} {{ ... }}", "desc": desc})
            continue
        # Function pointer field: ret (*name)(args)
        m_fp = re.match(r"^(.*?)\(\s*\*\s*([A-Za-z_]\w*)\s*\)\s*(\(.*\))$", code)
        if m_fp:
            fields.append({
                "name": m_fp.group(2),
                "type": f"{m_fp.group(1).strip()} (*){m_fp.group(3)}",
                "desc": desc,
            })
            continue
        # Standard field: type name[arr][:bits]
        m_std = re.match(r"^(.*?)([A-Za-z_]\w*)(\s*(?:\[[^\]]*\]|\:\s*\d+)?)$", code)
        if m_std:
            ftype = m_std.group(1).strip()
            fname = m_std.group(2).strip() + m_std.group(3).strip()
            fields.append({"name": fname, "type": ftype, "desc": desc})
        else:
            fields.append({"name": code, "type": "", "desc": desc})
    return fields


def _parse_enum_body(body):
    """Parse enum constants into ``[{"name", "type", "desc"}]``."""
    fields = []
    # Remove block comments while capturing inline /**< ... */ comments per entry
    for line in body.splitlines():
        s = line.strip()
        if not s or s.startswith(("/*", "*", "//", "#")):
            continue
        desc = ""
        m_c = re.search(r"/\*[!<*]*\s*(.*?)\s*\*/", s)
        if m_c:
            desc = _clean_comment_text(m_c.group(0))
            s = s[:m_c.start()].strip()
        s = re.sub(r"//.*", "", s).strip().rstrip(",")
        if not s or "=" not in s and not re.match(r"^[A-Za-z_]\w*$", s):
            continue
        if "=" in s:
            nm, val = s.split("=", 1)
            fields.append({"name": nm.strip(), "type": val.strip(), "desc": desc})
        else:
            fields.append({"name": s, "type": "", "desc": desc})
    return fields


def _build_header_index(repo):
    """Walk read-only Zephyr and LVGL header roots once."""
    indexed = []
    for origin, rel_root in _EXT_HEADER_ROOTS:
        abs_root = os.path.join(repo, rel_root)
        if not os.path.isdir(abs_root):
            continue
        for dp, _, fns in os.walk(abs_root):
            for fn in sorted(fns):
                if fn.endswith(".h"):
                    full = os.path.join(dp, fn)
                    rel = os.path.relpath(full, repo).replace(os.sep, "/")
                    indexed.append((origin, rel, full))
    return indexed


def _find_type_in_headers(kind, name, header_index, repo):
    """Locate a C struct/enum/union/typedef definition in Zephyr or LVGL headers."""
    if kind in ("struct", "enum", "union"):
        pat = re.compile(r"\b" + re.escape(kind) + r"\s+" + re.escape(name) + r"\s*\{")
        for origin, rel, full in header_index:
            txt = open(full, encoding="utf-8", errors="replace").read()
            m = pat.search(txt)
            if not m:
                continue
            open_b = txt.find("{", m.start())
            close_b = _find_matching_brace(txt, open_b)
            if close_b < 0:
                continue
            line = txt.count("\n", 0, m.start()) + 1
            end_line = txt.count("\n", 0, close_b) + 1
            body = txt[open_b + 1:close_b]
            fields = _parse_enum_body(body) if kind == "enum" else _parse_struct_body(body)
            src, _, _ = _read_source_span(repo, rel, line, end_line, max_lines=45)
            return {
                "id": "type-" + _slug(name),
                "name": name,
                "display_name": f"{kind} {name}",
                "kind": kind,
                "origin": origin,
                "origin_group": "lvgl" if origin == "LVGL" else "zephyr",
                "repo_file": rel,
                "line": line,
                "brief": _comment_brief_before(txt, m.start()),
                "fields": fields,
                "underlying": "",
                "source": src,
            }
        return None

    # Typedef resolution (e.g., lv_area_t, lv_display_t, lv_obj_t, mbox_channel_id_t)
    pat_td_block = re.compile(r"\btypedef\s+(struct|enum|union)\b[^{;]*\{")
    pat_td_alias = re.compile(r"\btypedef\s+([^;{}]+?)\s+" + re.escape(name) + r"\s*;")
    for origin, rel, full in header_index:
        txt = open(full, encoding="utf-8", errors="replace").read()
        if name not in txt:
            continue

        # Case A: typedef struct/enum/union { ... } name;
        for m in pat_td_block.finditer(txt):
            open_b = txt.find("{", m.start())
            close_b = _find_matching_brace(txt, open_b)
            if close_b < 0:
                continue
            tail = txt[close_b + 1:close_b + 120]
            if re.match(r"^\s*" + re.escape(name) + r"\s*;", tail):
                td_kind = m.group(1)
                line = txt.count("\n", 0, m.start()) + 1
                end_line = txt.count("\n", 0, close_b) + 1
                body = txt[open_b + 1:close_b]
                fields = _parse_enum_body(body) if td_kind == "enum" else _parse_struct_body(body)
                src, _, _ = _read_source_span(repo, rel, line, end_line, max_lines=45)
                return {
                    "id": "type-" + _slug(name),
                    "name": name,
                    "display_name": name,
                    "kind": f"typedef {td_kind}",
                    "origin": origin,
                    "origin_group": "lvgl" if origin == "LVGL" else "zephyr",
                    "repo_file": rel,
                    "line": line,
                    "brief": _comment_brief_before(txt, m.start()),
                    "fields": fields,
                    "underlying": "",
                    "source": src,
                }

        # Case B: typedef struct _lv_display_t lv_display_t; -> resolve struct _lv_display_t
        m_alias = pat_td_alias.search(txt)
        if m_alias:
            base = " ".join(m_alias.group(1).split())
            m_tag = re.match(r"^(struct|enum|union)\s+([A-Za-z_]\w*)$", base)
            if m_tag:
                resolved = _find_type_in_headers(m_tag.group(1), m_tag.group(2), header_index, repo)
                if resolved:
                    resolved["id"] = "type-" + _slug(name)
                    resolved["name"] = name
                    resolved["display_name"] = name
                    resolved["kind"] = f"typedef {m_tag.group(1)}"
                    return resolved
            line = txt.count("\n", 0, m_alias.start()) + 1
            src, _, _ = _read_source_span(repo, rel, line, line, max_lines=10)
            return {
                "id": "type-" + _slug(name),
                "name": name,
                "display_name": name,
                "kind": "typedef",
                "origin": origin,
                "origin_group": "lvgl" if origin == "LVGL" else "zephyr",
                "repo_file": rel,
                "line": line,
                "brief": _comment_brief_before(txt, m_alias.start()),
                "fields": [],
                "underlying": base,
                "source": src,
            }
    return None


def extract_glossary_types(repo, fn_items, app_types):
    """Resolve app-defined types plus Zephyr/LVGL types referenced in signatures."""
    types_by_name = {}
    for tp in app_types:
        types_by_name[tp["name"]] = tp

    ref_queue = []
    seen_refs = set()
    for fn in fn_items:
        for txt in [fn.get("return_type", "")] + [p.get("type", "") for p in fn.get("param_items", [])]:
            for ref in _collect_type_refs(txt):
                if (ref[0], ref[1]) not in seen_refs:
                    seen_refs.add((ref[0], ref[1]))
                    ref_queue.append(ref)
    for tp in app_types:
        for fld in tp.get("fields", []):
            for ref in _collect_type_refs(fld.get("type", "")):
                if (ref[0], ref[1]) not in seen_refs:
                    seen_refs.add((ref[0], ref[1]))
                    ref_queue.append(ref)

    header_index = _build_header_index(repo)
    ext_types = []
    for kind, name, _ in ref_queue:
        if name in types_by_name:
            continue
        resolved = _find_type_in_headers(kind, name, header_index, repo)
        if not resolved:
            continue
        total_f = len(resolved["fields"])
        if total_f > 24:
            resolved["fields"] = resolved["fields"][:24]
            resolved["truncated_fields"] = total_f - 24
        else:
            resolved["truncated_fields"] = 0
        resolved["used_by"] = []
        types_by_name[name] = resolved
        ext_types.append(resolved)

    all_types = list(app_types) + sorted(ext_types, key=lambda t: (t["origin"], t["name"]))

    # Compute used_by cross-references from functions and other glossary types
    for tp in all_types:
        tname = tp["name"]
        pat = re.compile(r"\b" + re.escape(tname) + r"\b")
        refs = []
        for fn in fn_items:
            sig_txt = " ".join(
                [fn.get("return_type", "")] + [p.get("type", "") for p in fn.get("param_items", [])]
            )
            if pat.search(sig_txt):
                refs.append({
                    "kind": "fn",
                    "id": fn["id"],
                    "name": fn["name"],
                    "app": fn["app"],
                    "repo_file": fn["repo_file"],
                })
        for other in all_types:
            if other["name"] == tname:
                continue
            fld_txt = " ".join(f.get("type", "") for f in other.get("fields", []))
            if pat.search(other.get("underlying", "")) or pat.search(fld_txt):
                refs.append({
                    "kind": "type",
                    "id": other["id"],
                    "name": other["display_name"],
                    "app": other["origin"],
                    "repo_file": other["repo_file"],
                })
        tp["used_by"] = refs

    return all_types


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


def _extract_fallback_functions(repo, files):
    """Pure-Python fallback extractor when Doxygen is unavailable."""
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
        if rel.endswith("docs_bundle.h"):
            continue
        full = os.path.join(repo, rel)
        try:
            text = open(full, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        for m in fn_re.finditer(text):
            name = m.group(2)
            if name in _C_CONTROL or name.startswith("__") or name.isupper():
                continue
            sig_start = m.start(1)
            doc = doc_comment_before(text, sig_start)
            parsed = parse_doc(doc[0]) if doc else {
                "brief": "", "details": "", "params": [], "returns": [], "retvals": [], "notes": []
            }
            sig = _strip_comments(m.group(1))
            is_def = m.group(4) == "{"
            line = _line_of(text, sig_start)
            app, domain, core = _classify_repo_file(rel)
            is_static = sig.startswith("static ")
            src, b_start, b_end = ("", 0, 0)
            if is_def:
                src, b_start, b_end = _read_source_span(repo, rel, line, 0, max_lines=220)
            rec = {
                "id": "fn-" + _slug(f"{app}-{os.path.basename(rel)}-{name}"),
                "name": name,
                "sig": sig,
                "return_type": sig.split(name, 1)[0].strip(),
                "param_specs": [],
                "param_items": _merge_param_specs([], parsed["params"]),
                "repo_file": rel,
                "line": line,
                "is_header": rel.endswith((".h", ".hpp")),
                "is_static": is_static,
                "app": app,
                "domain": domain,
                "core": core,
                "defined_in": "",
                "body_file": rel if is_def else "",
                "body_start": b_start,
                "body_end": b_end,
                "source": src,
                **parsed,
            }
            key = ("static", rel, name, line) if is_static else ("extern", domain, name)
            if key not in seen:
                seen[key] = len(items)
                items.append(rec)
            else:
                items[seen[key]] = _merge_fn_records(items[seen[key]], rec)
    return sorted(items, key=lambda x: (x["app"], x["domain"], x["repo_file"], x["line"]))


def extract_api(repo, files, work_dir=None):
    """Return ``{"functions": [...], "types": [...]}`` across ``files``."""
    dox = extract_with_doxygen(repo, files, work_dir=work_dir)
    if dox is not None:
        fn_items, app_types = dox
    else:
        fn_items, app_types = _extract_fallback_functions(repo, files), []
    all_types = extract_glossary_types(repo, fn_items, app_types)
    return {"functions": fn_items, "types": all_types}


def extract_files(repo, files, work_dir=None):
    """Return sorted list of extracted function dicts across ``files``."""
    return extract_api(repo, files, work_dir=work_dir)["functions"]
