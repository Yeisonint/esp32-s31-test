"""HTML rendering helpers: Sphinx site sources + unified standalone/embedded HTML."""
import base64
import html
import os
import re

_written = []


def T(s):
    return html.escape("" if s is None else str(s), quote=True)


def cell_code(s):
    return "<code>%s</code>" % T(s)


def tbl(headers, rows, numeric_cols=()):
    """Render an HTML table using .fw-table styling."""
    out = ['<div class="fw-scroll"><table class="fw-table"><thead><tr>']
    for i, h in enumerate(headers):
        cls = ' class="num"' if i in numeric_cols else ""
        out.append("<th%s>%s</th>" % (cls, T(h)))
    out.append("</tr></thead><tbody>")
    for r in rows:
        if r and len(r) == 1 and isinstance(r[0], str) and r[0].startswith("__GROUP__:"):
            out.append('<tr class="group"><td colspan="%d">%s</td></tr>' % (len(headers), T(r[0][10:])))
            continue
        out.append("<tr>")
        for i, c in enumerate(r):
            cls = ' class="num"' if i in numeric_cols else ""
            out.append("<td%s>%s</td>" % (cls, c))
        out.append("</tr>")
    out.append("</tbody></table></div>")
    return "".join(out)


def usage_bar(pct):
    color = "#4ade80" if pct < 75 else ("#ffd166" if pct < 90 else "#f87171")
    return ('<span class="fw-bar"><span style="width:%.1f%%;background:%s"></span></span>'
            '<span class="nowrap">%.1f%%</span>' % (min(100.0, max(0.0, pct)), color, pct))


def build_type_matcher(types):
    """Compile a single-pass regex and map from C type spellings to glossary anchor IDs."""
    mapping = {}
    for tp in types:
        tid = tp["id"]
        mapping[tp["display_name"]] = tid
        if tp["kind"] in ("struct", "enum", "union"):
            mapping[f"{tp['kind']} {tp['name']}"] = tid
        else:
            mapping[tp["name"]] = tid
    if not mapping:
        return None, {}
    keys = sorted(mapping.keys(), key=lambda s: (-len(s), s))
    alts = "|".join(re.escape(k).replace(r"\ ", r"\s+") for k in keys)
    rx = re.compile(r"(?<![A-Za-z0-9_])(" + alts + r")(?![A-Za-z0-9_])")
    return rx, mapping


def linkify_types(text, type_matcher, glossary_prefix="#"):
    """Escape ``text`` and wrap recognized type names in glossary links in one pass."""
    if not text:
        return ""
    if not type_matcher or not type_matcher[0]:
        return T(text)
    rx, mapping = type_matcher
    out = []
    last = 0
    for m in rx.finditer(text):
        if m.start() > last:
            out.append(T(text[last:m.start()]))
        raw_tok = m.group(1)
        norm_tok = " ".join(raw_tok.split())
        tid = mapping.get(norm_tok)
        if tid:
            out.append('<a class="type-link" href="%s%s" title="View %s in Type Glossary">%s</a>' % (
                T(glossary_prefix), T(tid), T(norm_tok), T(raw_tok)))
        else:
            out.append(T(raw_tok))
        last = m.end()
    if last < len(text):
        out.append(T(text[last:]))
    return "".join(out)


def fn_card(it, type_matcher=None, glossary_prefix="#"):
    """Render a concise interactive function card with expandable C source code."""
    loc = "%s:%d" % (it["repo_file"], it["line"])
    core = it.get("core", "HP Core")
    core_cls = "badge core lp" if "LP" in core else ("badge core shared" if "Shared" in core else "badge core")
    has_src = bool(it.get("source"))

    out = [
        '<div class="fn-card" id="%s" data-group="%s">' % (T(it["id"]), T(it["app"])),
        '<div class="fn-head" role="button" tabindex="0" aria-expanded="false">',
        '<div class="fn-head-top">',
        '<span class="fn-name">%s()</span>' % T(it["name"]),
        '<span class="fn-badges">',
        '<span class="%s">%s</span>' % (core_cls, T(core)),
        '<span class="badge loc">%s</span>' % T(loc),
    ]
    if has_src:
        out.append('<span class="code-toggle">{ } Source</span>')
    out.extend([
        '</span></div>',
        '<div class="sig"><code>%s</code></div>' % linkify_types(it["sig"], type_matcher, glossary_prefix),
        '</div>',
        '<div class="fn-body">',
    ])

    if it.get("brief"):
        out.append('<div class="brief">%s</div>' % T(it["brief"]))

    pitems = it.get("param_items") or []
    if pitems:
        lis = []
        for p in pitems:
            ptype = linkify_types(p.get("type", ""), type_matcher, glossary_prefix)
            pdesc = (" &mdash; " + T(p["desc"])) if p.get("desc") else ""
            tpart = (' (<span class="ptype">%s</span>)' % ptype) if ptype else ""
            lis.append("<li><code>%s</code>%s%s</li>" % (T(p.get("name") or "arg"), tpart, pdesc))
        out.append('<div class="fn-sec"><b>Params:</b><ul class="fn-list">%s</ul></div>' % "".join(lis))

    rtype = it.get("return_type", "").strip()
    rets = it.get("returns") or []
    retvals = it.get("retvals") or []
    if rets or retvals or (rtype and rtype not in ("void", "static void")):
        rparts = []
        if rtype and rtype not in ("void", "static void"):
            rparts.append('<span class="ptype">%s</span>' % linkify_types(rtype, type_matcher, glossary_prefix))
        for r in rets:
            rparts.append(T(r))
        for v, desc in retvals:
            rparts.append("<code>%s</code>%s" % (T(v), (" &mdash; " + T(desc)) if desc else ""))
        out.append('<div class="fn-sec"><b>Returns:</b> %s</div>' % (" &mdash; ".join(rparts)))

    out.append('</div>')

    if has_src:
        bfile = it.get("body_file") or it["repo_file"]
        span = "%s:%d-%d" % (bfile, it.get("body_start") or it["line"], it.get("body_end") or it["line"])
        out.append(
            '<div class="fn-code">'
            '<div class="code-bar"><span>%s</span></div>'
            '<pre class="c-src"><code>%s</code></pre>'
            '</div>' % (T(span), T(it["source"]))
        )

    out.append("</div>")
    return "".join(out)


def type_card(tp, type_matcher=None, glossary_prefix="#", api_prefix="#"):
    """Render a Type Glossary card showing fields/enumerators, C definition, and callers."""
    loc = "%s:%d" % (tp["repo_file"], tp["line"])
    out = [
        '<div class="type-card" id="%s" data-group="%s">' % (T(tp["id"]), T(tp["origin_group"])),
        '<div class="type-head">',
        '<div><span class="badge kind">%s</span> <span class="type-name">%s</span></div>' % (
            T(tp["kind"]), T(tp["display_name"])),
        '<div class="fn-badges"><span class="badge origin">%s</span><span class="badge loc">%s</span></div>' % (
            T(tp["origin"]), T(loc)),
        '</div>',
    ]
    if tp.get("brief"):
        out.append('<div class="brief">%s</div>' % T(tp["brief"]))

    fields = tp.get("fields") or []
    if fields:
        is_enum = "enum" in tp["kind"]
        hdrs = ["Enumerator", "Value", "Description"] if is_enum else ["Member", "Type", "Description"]
        rows = []
        for fld in fields:
            tcell = T(fld["type"]) if is_enum else (
                '<span class="ptype">%s</span>' % linkify_types(fld["type"], type_matcher, glossary_prefix)
            )
            rows.append([cell_code(fld["name"]), tcell, T(fld.get("desc", ""))])
        out.append(tbl(hdrs, rows))
        if tp.get("truncated_fields", 0) > 0:
            out.append('<div class="fn-sec">+ %d internal fields omitted; inspect header for full layout.</div>' % (
                tp["truncated_fields"],))
    elif tp.get("underlying"):
        out.append('<div class="fn-sec"><b>Underlying type:</b> <code>%s</code></div>' % (
            linkify_types(tp["underlying"], type_matcher, glossary_prefix),))

    if tp.get("source"):
        out.append(
            '<details class="type-src"><summary>C Definition (%s)</summary>'
            '<pre class="c-src"><code>%s</code></pre></details>' % (T(loc), T(tp["source"]))
        )

    used_by = tp.get("used_by") or []
    if used_by:
        chips = []
        for u in used_by:
            if u.get("kind") == "type":
                chips.append('<a class="fn-ref" href="%s%s">%s</a>' % (
                    T(glossary_prefix), T(u["id"]), T(u["name"])))
            else:
                chips.append('<a class="fn-ref" href="%s%s" title="%s">%s:%s()</a>' % (
                    T(api_prefix), T(u["id"]), T(u["repo_file"]), T(u["app"]), T(u["name"])))
        out.append('<div class="used-by"><b>Used by:</b>%s</div>' % "".join(chips))

    out.append("</div>")
    return "".join(out)


def write_file(path, text):
    """Write only when content changed so Sphinx rebuilds incrementally."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    _written.append(path)
    try:
        if open(path, encoding="utf-8").read() == text:
            return path
    except OSError:
        pass
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text)
    return path


RST_MARK = {2: "-", 3: "~", 4: "^"}


def rst_esc(s):
    return re.sub(r"([\\`*_|])", r"\\\1", str(s))


def rst_raw(fragment):
    return ".. raw:: html\n\n" + "\n".join(("   " + ln) if ln else "" for ln in fragment.split("\n")) + "\n\n"


def page_rst(page):
    t = rst_esc(page["title"])
    out = "%s\n%s\n\n" % (t, "=" * max(3, len(t)))
    for b in page["blocks"]:
        kind = b[0]
        if kind == "h":
            hdr = rst_esc(b[2])
            out += "%s\n%s\n\n" % (hdr, RST_MARK[b[1]] * max(3, len(hdr)))
        elif kind == "html":
            out += rst_raw(b[1])
        elif kind == "note":
            out += rst_raw('<div class="fw-note">%s</div>' % b[1])
    return out


def conf_py(version):
    return '''# Generated by gen_docs.py - do not edit.
project = "ESP32-S31 Zephyr Firmware"
author = "esp32-s31-test"
version = release = %r
extensions = ["myst_parser"]
html_theme = "sphinx_rtd_theme"
html_theme_options = {"navigation_depth": 3, "collapse_navigation": False, "titles_only": False}
html_static_path = ["_static"]
html_css_files = ["fw.css"]
html_js_files = ["fw.js"]
html_show_sourcelink = False
html_copy_source = False
html_show_sphinx = False
source_suffix = {".rst": "restructuredtext", ".md": "markdown"}
suppress_warnings = ["myst.xref_missing", "myst.header", "toc.not_included", "misc.highlighting_failure"]
''' % version


def _sphinx_cross_links(pg):
    """Rewrite intra-bundle #type- and #fn- links into multi-page Sphinx relative links."""
    if pg["id"] not in ("api", "glossary"):
        return pg
    out_blocks = []
    for b in pg["blocks"]:
        if b[0] == "html":
            txt = b[1]
            if pg["id"] == "api":
                txt = txt.replace('href="#type-', 'href="glossary.html#type-')
                txt = txt.replace('href="#glossary-top"', 'href="glossary.html"')
            elif pg["id"] == "glossary":
                txt = txt.replace('href="#fn-', 'href="api.html#fn-')
            out_blocks.append(("html", txt))
        else:
            out_blocks.append(b)
    copy_pg = dict(pg)
    copy_pg["blocks"] = out_blocks
    return copy_pg


def write_sphinx(out_src, pages, version, skill_dir):
    _written.clear()
    for fname in ("fw.css", "fw.js"):
        src_asset = os.path.join(skill_dir, "assets", fname)
        write_file(os.path.join(out_src, "_static", fname), open(src_asset, encoding="utf-8").read())
    # Disable RTD flyout external script for strict offline operation
    write_file(os.path.join(out_src, "_static", "js", "versions.js"),
               "/* Read-the-Docs flyout disabled: documentation is offline. */\n")
    write_file(os.path.join(out_src, "conf.py"), conf_py(version))
    idx = (
        "ESP32-S31 Zephyr Documentation\n"
        "==============================\n\n"
        "Generated by the ``/fw-docs`` skill from repository sources, hardware guides, "
        "applications, build outputs, and type definitions. A single-file standalone HTML copy "
        "(``--standalone``) is available for offline distribution and on-device ``/docs`` serving.\n\n"
        ".. toctree::\n   :numbered:\n   :maxdepth: 2\n   :caption: Contents\n\n"
    )
    for pg in pages:
        idx += "   %s\n" % pg["id"]
    write_file(os.path.join(out_src, "index.rst"), idx)
    for pg in pages:
        if "md" in pg:
            write_file(os.path.join(out_src, pg["id"] + ".md"), pg["md"])
        else:
            write_file(os.path.join(out_src, pg["id"] + ".rst"), page_rst(_sphinx_cross_links(pg)))
    return len(_written)


def slug(s):
    return re.sub(r"[^a-z0-9]+", "-", s.lower()).strip("-")


def md_to_html(md, inline_images=None):
    from markdown_it import MarkdownIt
    h = MarkdownIt("commonmark", {"html": True}).enable("table").render(md)
    h = re.sub(r'<a href="(?!#)[^"]*">(.*?)</a>', r"\1", h, flags=re.S)
    if inline_images:
        def _repl(m):
            src, alt = m.group(1), m.group(2)
            base = os.path.basename(src)
            if base in inline_images:
                return '<img src="data:image/png;base64,%s" alt="%s">' % (inline_images[base], T(alt))
            return '<em>[image: %s]</em>' % T(alt)
        h = re.sub(r'<img src="([^"]+)" alt="([^"]*)"[^>]*/?>', _repl, h)
    else:
        h = re.sub(r'<img src="(?!data:)[^"]*" alt="([^"]*)"[^>]*>', r"<em>[image: \1]</em>", h)
    return h


def blocks_html(blocks):
    out, used = [], {}
    for b in blocks:
        if b[0] == "h":
            sid = slug(b[2])
            used[sid] = used.get(sid, 0) + 1
            if used[sid] > 1:
                sid = "%s-%d" % (sid, used[sid])
            out.append('<h%d id="%s">%s</h%d>' % (b[1], sid, T(b[2]), b[1]))
        elif b[0] == "html":
            out.append(b[1])
        elif b[0] == "note":
            out.append('<div class="fw-note">%s</div>' % b[1])
    return "\n".join(out)


NAV_JS = r"""
(function () {
  var pages = document.querySelectorAll('.page'), links = document.querySelectorAll('#side nav a');
  var backBtn = document.getElementById('back-btn'), side = document.getElementById('side');
  var menuBtn = document.getElementById('menu-btn');
  var navHist = [];

  if (menuBtn && side) {
    menuBtn.addEventListener('click', function () { side.classList.toggle('open'); });
  }

  function show(id, skipScroll) {
    pages.forEach(function (p) { p.classList.toggle('on', p.id === id); });
    links.forEach(function (a) { a.classList.toggle('on', a.getAttribute('data-p') === id); });
    var t = document.querySelector('#' + id + ' h1');
    document.getElementById('crumb').textContent = 'Docs \u00bb ' + (t ? t.textContent : '');
    if (side) { side.classList.remove('open'); }
    if (!skipScroll) { window.scrollTo(0, 0); }
  }

  function clearScopeFiltersFor(el) {
    var page = el.closest('.page');
    if (!page) { return; }
    var inp = page.querySelector('.fw-filter');
    var allPill = page.querySelector('.fw-pill[data-group="all"]');
    if (inp && inp.value) { inp.value = ''; }
    if (allPill && !allPill.classList.contains('on')) {
      page.querySelectorAll('.fw-pill').forEach(function (b) { b.classList.toggle('on', b === allPill); });
    }
    if (window.fwApplyFilter && inp) { window.fwApplyFilter(inp.getAttribute('data-scope')); }
    var det = el.closest('details.api-file');
    if (det) { det.open = true; }
  }

  function flashEl(el) {
    el.classList.remove('flash-target');
    void el.offsetWidth;
    el.classList.add('flash-target');
    setTimeout(function () { el.classList.remove('flash-target'); }, 1600);
  }

  function navigateToHash(rawHash, pushHist) {
    var h = (rawHash || '').replace(/^#/, '');
    if (!h) { show(pages[0].id, true); return; }
    if (h === 'glossary-top') {
      show('p-glossary', false);
      if (pushHist) { history.pushState(null, '', '#p-glossary'); }
      return;
    }
    var target = document.getElementById(h);
    if (target && target.classList.contains('page')) {
      show(target.id, false);
      if (pushHist) { history.pushState(null, '', '#' + h); }
      return;
    }
    if (target) {
      var pg = target.closest('.page');
      if (pg) {
        clearScopeFiltersFor(target);
        show(pg.id, true);
        if (pushHist) { history.pushState(null, '', '#' + h); }
        target.scrollIntoView({behavior: 'smooth', block: 'center'});
        flashEl(target);
      }
      return;
    }
    show(pages[0].id, true);
  }

  links.forEach(function (a) {
    a.addEventListener('click', function (e) {
      e.preventDefault();
      var pid = a.getAttribute('data-p');
      if (location.hash !== '#' + pid) {
        navHist.push(location.hash || ('#' + pages[0].id));
        history.pushState(null, '', '#' + pid);
      }
      show(pid, false);
      if (backBtn) { backBtn.classList.toggle('fw-hide', navHist.length === 0); }
    });
  });

  if (backBtn) {
    backBtn.addEventListener('click', function () {
      if (navHist.length) {
        var prev = navHist.pop();
        backBtn.classList.toggle('fw-hide', navHist.length === 0);
        history.replaceState(null, '', prev);
        navigateToHash(prev, false);
      } else {
        history.back();
      }
    });
  }

  window.addEventListener('hashchange', function () { navigateToHash(location.hash, false); });
  navigateToHash(location.hash || ('#' + pages[0].id), false);

  var q = document.getElementById('q');
  function applyGlobal() {
    var s = q.value.trim().toLowerCase();
    pages.forEach(function (p) {
      var hit = 0;
      p.querySelectorAll('tbody tr, .fn-card, .type-card, .fw-feature').forEach(function (el) {
        var ok = !s || el.textContent.toLowerCase().indexOf(s) >= 0;
        el.classList.toggle('fw-hide', !ok);
        if (ok) { hit++; }
      });
      p.querySelectorAll('details.api-file').forEach(function (det) {
        var any = det.querySelector('.fn-card:not(.fw-hide)') !== null;
        det.classList.toggle('fw-hide', !any);
        if (any && s) { det.open = true; }
      });
      p.querySelectorAll('.api-app, .glossary-sec').forEach(function (sec) {
        var any = sec.querySelector('.fn-card:not(.fw-hide), .type-card:not(.fw-hide)') !== null;
        sec.classList.toggle('fw-hide', !any);
      });
      var nav = document.querySelector('#side nav a[data-p="' + p.id + '"]');
      if (nav) { nav.classList.toggle('nomatch', !!s && hit === 0 && p.textContent.toLowerCase().indexOf(s) < 0); }
    });
  }
  if (q) { q.addEventListener('input', applyGlobal); }

  document.addEventListener('click', function (e) {
    var a = e.target.closest && e.target.closest('a[href^="#"]');
    if (!a || a.closest('#side nav')) { return; }
    var href = a.getAttribute('href');
    if (!href || href === '#') { return; }
    e.preventDefault();
    e.stopPropagation();
    navHist.push(location.hash || ('#' + pages[0].id));
    if (backBtn) { backBtn.classList.toggle('fw-hide', false); }
    navigateToHash(href, true);
  });
})();
"""


def standalone_html(pages, version, skill_dir, image_dir=None):
    css = open(os.path.join(skill_dir, "assets", "fw.css"), encoding="utf-8").read()
    css += "\n" + open(os.path.join(skill_dir, "assets", "standalone.css"), encoding="utf-8").read()
    js = open(os.path.join(skill_dir, "assets", "fw.js"), encoding="utf-8").read()
    inline_images = {}
    if image_dir and os.path.isdir(image_dir):
        for fn in sorted(os.listdir(image_dir)):
            if fn.lower().endswith((".png", ".jpg", ".jpeg")):
                raw = open(os.path.join(image_dir, fn), "rb").read()
                inline_images[fn] = base64.b64encode(raw).decode("ascii")
    nav, body = [], []
    for i, pg in enumerate(pages, 1):
        pid = "p-%s" % pg["id"]
        nav.append('<a href="#%s" data-p="%s">%d. %s</a>' % (pid, pid, i, T(pg["title"])))
        content = md_to_html(pg["md"], inline_images=inline_images) if "md" in pg else blocks_html(pg["blocks"])
        if "md" in pg:
            content = re.sub(r"^<h1>.*?</h1>", "", content, count=1, flags=re.S)
        body.append('<section class="page" id="%s"><h1>%d. %s</h1>%s</section>' % (pid, i, T(pg["title"]), content))
    return (
        '<!DOCTYPE html>\n<html lang="en"><head><meta charset="utf-8">'
        '<title>ESP32-S31 Zephyr Docs %s</title>'
        '<meta name="viewport" content="width=device-width, initial-scale=1">'
        '<style>%s</style></head><body>'
        '<header id="top"><div class="top-left">'
        '<button id="menu-btn" type="button" aria-label="Toggle navigation">&#9776;</button>'
        '<h1>ESP32-S31 Dual-Core Test Portal</h1><span class="ver">%s</span></div>'
        '<nav class="top-nav"><a class="nav-btn alt" href="/">&larr; Test Console</a>'
        '<span class="nav-btn cur">Embedded Docs</span></nav></header>'
        '<aside id="side"><div class="side-home"><a href="/">&larr; Back to Test Console</a></div>'
        '<input id="q" type="search" placeholder="Search docs..."><nav>%s</nav></aside>'
        '<div id="main"><div id="bar">'
        '<button id="back-btn" type="button" class="fw-hide">&larr; Back</button>'
        '<span id="crumb"></span></div>%s</div>'
        '<script>%s</script><script>%s</script></body></html>\n'
        % (T(version), css, T(version), "".join(nav), "\n".join(body), js, NAV_JS)
    )
