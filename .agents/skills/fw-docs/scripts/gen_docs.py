#!/usr/bin/env python3
"""Generate Sphinx sources (rst/md + static assets + conf.py) and optional standalone HTML."""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
SKILL_DIR = os.path.dirname(SCRIPT_DIR)
REPO = os.path.abspath(os.path.join(SKILL_DIR, "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)

import api_extract  # noqa: E402
import site_render as sr  # noqa: E402
from site_render import T, cell_code, fn_card, tbl, usage_bar  # noqa: E402


def read(path, default=""):
    try:
        return open(path, encoding="utf-8", errors="replace").read()
    except OSError:
        return default


def git_version():
    try:
        out = subprocess.check_output(
            ["git", "-C", REPO, "describe", "--tags", "--always", "--dirty"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        return out or "dev"
    except Exception:
        return "dev"


def sha256_short(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        while True:
            chunk = fh.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()[:12]


def discover_apps(filter_apps):
    apps_root = os.path.join(REPO, "apps")
    if not os.path.isdir(apps_root):
        return []
    all_apps = sorted(
        d for d in os.listdir(apps_root)
        if os.path.isfile(os.path.join(apps_root, d, "CMakeLists.txt"))
    )
    if filter_apps:
        return [a for a in all_apps if a in filter_apps]
    return all_apps


def copy_hw_images(out_src):
    src_img = os.path.join(REPO, "hardware", "images")
    dst_img = os.path.join(out_src, "_static", "images")
    if not os.path.isdir(src_img):
        return
    os.makedirs(dst_img, exist_ok=True)
    for fn in sorted(os.listdir(src_img)):
        if fn.lower().endswith((".png", ".jpg", ".jpeg", ".svg")):
            shutil.copy2(os.path.join(src_img, fn), os.path.join(dst_img, fn))


def rewrite_md_links(md_text, img_prefix="_static/images/"):
    """Normalize local links/images in embedded Markdown for offline Sphinx/standalone builds."""
    # Rewrite relative image links to copied _static/images/
    md_text = re.sub(r"!\[([^\]]*)\]\((?:\./)?images/([^)]+)\)", r"![\1](" + img_prefix + r"\2)", md_text)
    md_text = re.sub(r"!\[([^\]]*)\]\((?:\.\./)*hardware/images/([^)]+)\)", r"![\1](" + img_prefix + r"\2)", md_text)
    # Remove file:// scheme links or turn external http(s) links to plain code/text
    md_text = re.sub(r"\[([^\]]+)\]\(file:///[^)]+\)", r"`\1`", md_text)
    return md_text


def build_overview_page(version, apps):
    west_txt = read(os.path.join(REPO, "manifest", "west.yml"))
    rev_m = re.search(r"revision:\s*(\S+)", west_txt)
    west_rev = rev_m.group(1) if rev_m else "unknown"

    cards = [
        ("Target SoC", "ESP32-S31NRV16 (Dual RISC-V HP @ 300 MHz + LP core, 16 MB Flash, 16 MB PSRAM)"),
        ("Board Target", "esp32s31_function_coreboard/esp32s31/hpcore & lpcore"),
        ("Zephyr Manifest", f"manifest/west.yml tracking {west_rev}"),
        ("Displays", "ILI9341 240x320 SPI TFT (DMA) + SSD1306 128x32 I2C OLED via LVGL v9"),
        ("Connectivity", "RGMII Gigabit Ethernet (YT8531 PHY), Wi-Fi, Bluetooth LE, DHCPv4, ICMP"),
        ("Remote Shell", "Zephyr SSH server (port 22, NVS host key) + built-in SPI/I2C/GPIO/Net/Wi-Fi/BT shells"),
    ]
    feat_html = '<div class="fw-features">' + "".join(
        '<div class="fw-feature"><b>%s</b><small>%s</small></div>' % (T(k), T(v)) for k, v in cards
    ) + "</div>"

    summary_rows = [
        [cell_code("Version"), T(version)],
        [cell_code("Applications"), T(", ".join(apps) if apps else "none")],
        [cell_code("Build script"), cell_code("./scripts/build.sh -c <hp|lp|both> <app>")],
        [cell_code("Flash script"), cell_code("./scripts/flash.sh -c <hp|lp> -p /dev/ttyACM0 -r <app>")],
        [cell_code("Docs command"), cell_code(".agents/skills/fw-docs/scripts/fw_docs.sh --standalone --clean")],
    ]
    return {
        "id": "overview",
        "title": "System Overview",
        "blocks": [
            ("html", feat_html),
            ("h", 2, "Workspace Summary"),
            ("html", tbl(["Item", "Value"], summary_rows)),
        ],
    }


def build_hardware_page():
    hw_files = [
        ("Overview", "hardware/README.md"),
        ("CoreBoard", "hardware/esp32-s31-function-coreboard-1.md"),
        ("2.8-inch TFT LCD", "hardware/weact-tft-lcd-module.md"),
        ("128x32 I2C OLED", "hardware/ssd1306-oled-128x32.md"),
    ]
    chunks = ["# Hardware Reference\n"]
    for label, rel in hw_files:
        txt = read(os.path.join(REPO, rel))
        if not txt:
            continue
        # Demote H1 in embedded docs to H2 so the page keeps a single H1
        txt = re.sub(r"^# (.+)$", r"## \1", txt, flags=re.M)
        chunks.append(rewrite_md_links(txt))
    return {"id": "hardware", "title": "Hardware Reference", "md": "\n\n---\n\n".join(chunks)}


def parse_memory_from_map(map_path):
    """Extract Flash and SRAM/PSRAM section totals from a Zephyr zephyr.map."""
    txt = read(map_path)
    if not txt:
        return []
    # Check if linker Memory Configuration table is present
    m = re.search(r"Memory Configuration\s+Name\s+Origin\s+Length\s+Attributes\s+(.*?)\n\n", txt, re.S)
    regions = {}
    if m:
        for ln in m.group(1).splitlines():
            parts = ln.split()
            if len(parts) >= 3 and parts[1].startswith("0x") and parts[2].startswith("0x"):
                regions[parts[0]] = int(parts[2], 16)
    sec_totals = {}
    for ln in txt.splitlines():
        mm = re.match(r"^(\.\S+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)", ln)
        if not mm:
            continue
        name, addr, size = mm.group(1), int(mm.group(2), 16), int(mm.group(3), 16)
        if size > 0 and not name.startswith((".debug", ".comment", ".riscv", ".symtab", ".strtab", ".shstrtab")):
            sec_totals[name] = (addr, size)

    # Summarize main ESP32-S31 buckets
    sram_used = sum(sz for nm, (addr, sz) in sec_totals.items()
                    if 0x2F000000 <= addr < 0x2F100000 and nm != ".last_ram_section")
    ext_used = sum(sz for nm, (addr, sz) in sec_totals.items() if 0x48000000 <= addr < 0x50000000)
    flash_used = sum(sz for nm, (addr, sz) in sec_totals.items()
                     if (0x40000000 <= addr < 0x48000000 or 0x00000000 < addr < 0x01000000) and sz > 0)
    rows = []
    if sram_used and "sram0_0_seg" in regions:
        cap = regions["sram0_0_seg"]
        rows.append(("Internal SRAM (sram0_0_seg)", sram_used, cap))
    if ext_used:
        cap = regions.get("ext_dram_seg", 16 * 1024 * 1024)
        rows.append(("External PSRAM (ext_dram_seg)", ext_used, cap))
    if flash_used:
        cap = regions.get("FLASH", 16 * 1024 * 1024)
        rows.append(("Flash / XIP Image", flash_used, cap))
    return rows


def collect_artifacts_for_app(app):
    """Inspect build/<app>/<core>/ for generated ELF/BIN/MAP files."""
    rows, mem_rows = [], []
    base = os.path.join(REPO, "build", app)
    if not os.path.isdir(base):
        return rows, mem_rows
    for core in ("hpcore", "lpcore"):
        cdir = os.path.join(base, core)
        if not os.path.isdir(cdir):
            continue
        # Discover domain subdirs (sysbuild) or single-domain zephyr/
        candidates = []
        if os.path.isdir(os.path.join(cdir, "zephyr")):
            candidates.append((core, cdir))
        for sub in sorted(os.listdir(cdir)):
            zdir = os.path.join(cdir, sub, "zephyr")
            if os.path.isdir(zdir):
                candidates.append((f"{core}/{sub}", os.path.join(cdir, sub)))
        for label, d in candidates:
            zdir = os.path.join(d, "zephyr")
            for artifact in ("zephyr.bin", "zephyr.elf"):
                ap = os.path.join(zdir, artifact)
                if os.path.isfile(ap):
                    sz = os.path.getsize(ap)
                    rows.append([
                        cell_code(app),
                        T(label),
                        cell_code(artifact),
                        f"{sz:,} B",
                        cell_code(sha256_short(ap)),
                    ])
            mp = os.path.join(zdir, "zephyr.map")
            if os.path.isfile(mp):
                for rname, used, cap in parse_memory_from_map(mp):
                    pct = (used * 100.0 / cap) if cap else 0.0
                    mem_rows.append([
                        cell_code(app),
                        T(label),
                        T(rname),
                        f"{used:,} B",
                        f"{cap:,} B",
                        usage_bar(pct),
                    ])
    return rows, mem_rows


def build_apps_page(apps):
    app_rows, art_rows, mem_rows = [], [], []
    for app in apps:
        adir = os.path.join(REPO, "apps", app)
        prj = read(os.path.join(adir, "prj.conf"))
        enabled = []
        for flag, tag in [
            ("CONFIG_LVGL=y", "LVGL"),
            ("CONFIG_NETWORKING=y", "Networking"),
            ("CONFIG_WIFI=y", "Wi-Fi"),
            ("CONFIG_BT=y", "BLE"),
            ("CONFIG_SSH_SERVER=y", "SSH"),
            ("CONFIG_SHELL=y", "Shell"),
            ("CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y", "PSRAM"),
            ("CONFIG_DMA=y", "DMA"),
        ]:
            if flag in prj:
                enabled.append(tag)
        has_lp = "yes" if os.path.isdir(os.path.join(adir, "remote")) else "hpcore only"
        overlays = []
        bdir = os.path.join(adir, "boards")
        if os.path.isdir(bdir):
            overlays = sorted(f for f in os.listdir(bdir) if f.endswith(".overlay"))
        app_rows.append([
            cell_code(app),
            T(has_lp),
            T(", ".join(enabled) if enabled else "minimal"),
            cell_code(", ".join(overlays) if overlays else "-"),
        ])
        ar, mr = collect_artifacts_for_app(app)
        art_rows.extend(ar)
        mem_rows.extend(mr)

    blocks = [
        ("h", 2, "Applications Matrix"),
        ("html", tbl(["App", "Cores", "Subsystems", "Overlays"], app_rows)),
        ("h", 2, "Memory Usage (from built zephyr.map)"),
    ]
    if mem_rows:
        blocks.append(("html", tbl(["App", "Domain", "Region", "Used", "Capacity", "Usage"], mem_rows, numeric_cols=(3, 4))))
    else:
        blocks.append(("note", "No built <code>zephyr.map</code> found under <code>build/&lt;app&gt;/</code>. Run <code>fw_docs.sh --fresh-build</code> or build with <code>fw_build.sh</code> first."))
    blocks.append(("h", 2, "Build Artifacts"))
    if art_rows:
        blocks.append(("html", tbl(["App", "Domain", "Artifact", "Size", "SHA-256"], art_rows, numeric_cols=(3,))))
    else:
        blocks.append(("note", "No built ELF/BIN artifacts found under <code>build/&lt;app&gt;/</code>."))
    return {"id": "apps", "title": "Applications & Memory", "blocks": blocks}


def build_api_page(apps):
    src_files = []
    for app in apps:
        src_dir = os.path.join(REPO, "apps", app)
        for dp, _, fn in os.walk(src_dir):
            if any(skip in dp for skip in ("/build", "/graphify-out")):
                continue
            for f in fn:
                if f.endswith((".c", ".h", ".cpp", ".hpp")):
                    src_files.append(os.path.relpath(os.path.join(dp, f), REPO))
    items = api_extract.extract_files(REPO, src_files)

    cards_html = ['<input class="fw-filter" type="search" data-scope="api-cards" data-count="api-count" placeholder="Filter documented functions (name, file, @brief)...">'
                  '<div class="fw-count"><span>%d documented function(s)</span><span id="api-count"></span></div>'
                  '<div id="api-cards">' % len(items)]
    cur_file = None
    for it in items:
        if it["repo_file"] != cur_file:
            cur_file = it["repo_file"]
            cards_html.append("<h3>%s</h3>" % T(cur_file))
        cards_html.append(fn_card(it))
    if not items:
        cards_html.append('<div class="fw-note">No Doxygen-commented functions (<code>/** ... */</code>, <code>///</code>) found in the selected application sources yet.</div>')
    cards_html.append("</div>")
    return {
        "id": "api",
        "title": "API Reference",
        "blocks": [("html", "".join(cards_html))],
        "fn_count": len(items),
    }


def build_guides_page(apps):
    chunks = ["# Project Guides\n"]
    root_readme = read(os.path.join(REPO, "README.md"))
    if root_readme:
        txt = re.sub(r"^# (.+)$", r"## \1", root_readme, flags=re.M)
        chunks.append(rewrite_md_links(txt))
    for app in apps:
        rm = read(os.path.join(REPO, "apps", app, "README.md"))
        if rm:
            txt = re.sub(r"^# (.+)$", r"## \1", rm, flags=re.M)
            chunks.append(rewrite_md_links(txt))
    return {"id": "guides", "title": "Project Guides", "md": "\n\n---\n\n".join(chunks)}


def main():
    ap = argparse.ArgumentParser(description="Generate ESP32-S31 Zephyr Sphinx documentation.")
    ap.add_argument("--out", required=True, help="Output root (sources go to <out>/src)")
    ap.add_argument("--version", default="", help="Override version label")
    ap.add_argument("--app", action="append", default=[], help="Filter app name (repeatable)")
    ap.add_argument("--standalone", action="store_true", help="Write standalone single-file HTML")
    a = ap.parse_args()

    out_dir = os.path.abspath(a.out)
    out_src = os.path.join(out_dir, "src")
    out_html = os.path.join(out_dir, "html")
    version = a.version.strip() or git_version()
    apps = discover_apps(a.app)

    copy_hw_images(out_src)
    api_pg = build_api_page(apps)
    pages = [
        build_overview_page(version, apps),
        build_hardware_page(),
        build_apps_page(apps),
        api_pg,
        build_guides_page(apps),
    ]

    n_written = sr.write_sphinx(out_src, pages, version, SKILL_DIR)
    standalone_path = ""
    standalone_bytes = 0
    if a.standalone:
        os.makedirs(out_html, exist_ok=True)
        safe_ver = re.sub(r"[^A-Za-z0-9._-]+", "_", version)
        standalone_path = os.path.join(out_html, f"esp32_s31_docs_{safe_ver}_standalone.html")
        html_doc = sr.standalone_html(
            pages, version, SKILL_DIR,
            image_dir=os.path.join(REPO, "hardware", "images"),
        )
        with open(standalone_path, "w", encoding="utf-8") as fh:
            fh.write(html_doc)
        standalone_bytes = os.path.getsize(standalone_path)

    stats = {
        "version": version,
        "apps": apps,
        "written": n_written,
        "functions": api_pg.get("fn_count", 0),
        "standalone_path": standalone_path,
        "standalone_bytes": standalone_bytes,
    }
    os.makedirs(out_src, exist_ok=True)
    with open(os.path.join(out_src, "stats.json"), "w", encoding="utf-8") as fh:
        json.dump(stats, fh, indent=2)
    print(f"gen_docs: version={version} apps={len(apps)} functions={stats['functions']}", file=sys.stderr)


if __name__ == "__main__":
    main()
