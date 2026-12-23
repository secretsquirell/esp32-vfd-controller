#!/usr/bin/env python3
"""Write an .html and a .pdf copy next to each Markdown file, so the docs open in any browser.

    python3 tools/md2html.py            # README.md and docs/*.md
    python3 tools/md2html.py FILE.md    # just these
    python3 tools/md2html.py --no-pdf   # HTML only

Needs the Python 'markdown' package (pip3 install markdown). The PDFs are printed by Google Chrome
(or Chromium) in headless mode; set CHROME=/path/to/chrome if it isn't found.
Links to other .md files are changed to point at their .html copies.
"""
import html
import os
import pathlib
import re
import shutil
import subprocess
import sys

try:
    import markdown
except ImportError:
    sys.exit("md2html: the Python 'markdown' package is missing. Install it with:  pip3 install markdown")

ROOT = pathlib.Path(__file__).resolve().parent.parent

CSS = """
:root { color-scheme: light dark; --fg:#1f2328; --bg:#fff; --muted:#59636e; --line:#d1d9e0; --code:#f6f8fa; --link:#0969da; }
@media (prefers-color-scheme: dark) { :root { --fg:#e6edf3; --bg:#0d1117; --muted:#9198a1; --line:#3d444d; --code:#161b22; --link:#4493f8; } }
body { font: 16px/1.6 -apple-system, BlinkMacSystemFont, "Segoe UI", Helvetica, Arial, sans-serif;
       color: var(--fg); background: var(--bg); max-width: 1000px; margin: 0 auto; padding: 24px 20px 60px; }
h1, h2 { border-bottom: 1px solid var(--line); padding-bottom: .3em; }
h1, h2, h3 { margin-top: 1.6em; line-height: 1.25; }
a { color: var(--link); }
code { font: 85% ui-monospace, SFMono-Regular, Menlo, monospace; background: var(--code); padding: .15em .35em; border-radius: 4px; }
pre { background: var(--code); padding: 14px; border-radius: 6px; overflow-x: auto; }
pre code { background: none; padding: 0; }
table { border-collapse: collapse; display: block; overflow-x: auto; margin: 1em 0; }
th, td { border: 1px solid var(--line); padding: 6px 12px; vertical-align: top; }
th { background: var(--code); text-align: left; }
tr:nth-child(even) td { background: color-mix(in srgb, var(--code) 60%, transparent); }
img { max-width: 100%; background: #fff; }
@media print {
  :root { --fg:#000; --bg:#fff; --muted:#444; --line:#999; --code:#f2f2f2; --link:#0645ad; }
  body { max-width: none; padding: 0; font-size: 10.5pt; }
  table { display: table; width: 100%; font-size: 9pt; }
  pre { white-space: pre-wrap; word-break: break-all; overflow: visible; }
  tr, img, pre { break-inside: avoid; }
  h1, h2, h3 { break-after: avoid; }
}
@page { size: letter; margin: 15mm 14mm; }
blockquote { color: var(--muted); border-left: 4px solid var(--line); margin: 0; padding: 0 1em; }
"""

LINK = re.compile(r'href="(?![a-z]+:|#)([^"#]+)\.md(#[^"]*)?"')


def convert(md_path: pathlib.Path) -> pathlib.Path:
    text = md_path.read_text(encoding="utf-8")
    body = markdown.markdown(text, extensions=["tables", "fenced_code", "sane_lists", "toc"])
    body = LINK.sub(lambda m: f'href="{m.group(1)}.html{m.group(2) or ""}"', body)
    m = re.search(r"^#\s+(.+)$", text, re.M)
    title = html.escape(m.group(1).strip() if m else md_path.stem)
    widest = max((len(re.findall(r"<th[ >]", t)) for t in re.findall(r"<thead>.*?</thead>", body, re.S)), default=0)
    page = "<style>@page { size: letter landscape; }</style>\n" if widest >= 8 else ""
    out = md_path.with_suffix(".html")
    out.write_text(
        "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
        "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        f"<title>{title}</title>\n<style>{CSS}</style>\n{page}</head>\n<body>\n"
        f"<!-- Generated from {md_path.name} by tools/md2html.py. Edit the .md file, then run: make docs -->\n"
        f"{body}\n</body></html>\n",
        encoding="utf-8",
    )
    return out


def find_chrome():
    for c in [os.environ.get("CHROME"),
              "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
              "/Applications/Chromium.app/Contents/MacOS/Chromium",
              shutil.which("google-chrome"), shutil.which("chromium"), shutil.which("chromium-browser")]:
        if c and os.path.exists(c):
            return c
    try:  # Playwright's bundled Chromium, if installed
        from playwright.sync_api import sync_playwright
        with sync_playwright() as p:
            path = p.chromium.executable_path
        return path if os.path.exists(path) else None
    except Exception:
        return None


def to_pdf(chrome: str, html_path: pathlib.Path) -> pathlib.Path:
    out = html_path.with_suffix(".pdf")
    subprocess.run([chrome, "--headless=new", "--disable-gpu", "--no-sandbox", "--no-pdf-header-footer",
                    f"--print-to-pdf={out}", html_path.as_uri()],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    return out


def main() -> None:
    args = sys.argv[1:]
    pdf = "--no-pdf" not in args
    files = [pathlib.Path(a).resolve() for a in args if a != "--no-pdf"]
    files = files or [ROOT / "README.md", *sorted((ROOT / "docs").glob("*.md"))]
    chrome = find_chrome() if pdf else None
    if pdf and not chrome:
        print("md2html: Chrome not found, so no PDFs (set CHROME=/path/to/chrome)", file=sys.stderr)
    for f in files:
        h = convert(f)
        made = [h.name]
        if chrome:
            made.append(to_pdf(chrome, h).name)
        print(f"  {f.relative_to(ROOT)} -> {', '.join(made)}")


if __name__ == "__main__":
    main()
