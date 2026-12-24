#!/usr/bin/env python3
"""Firmware version numbers and release notes, worked out from git tags and history.

Versions are MAJOR.MINOR (0.4, 0.5 ... 0.12, 1.0). Each firmware release is tagged vMAJOR.MINOR.

  * Every release raises MINOR by one.
  * VERSION (top of the repo) holds the lowest version the next release may have. To make a
    major release, set it to the new major with minor 0 (`make major` does this), commit and push:
    the next release is then 1.0, and the ones after it 1.1, 1.2 ...

The tablet app is numbered the same way on its own: add --app to any command. Its releases are
tagged app-vMAJOR.MINOR, its starting/major version is in android-app/VERSION, and its notes list only
the commits that changed the app.

Commands:
  release.py version          the next release's version (what the next GitHub build will be)
  release.py current          the newest released version, or nothing if there is none
  release.py notes [VERSION]  release notes (Markdown) for the changes since the last release
  release.py major            write the next major version to VERSION

Needs the git history and tags (GitHub's checkout uses fetch-depth: 0 for this).
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = "--app" in sys.argv
if APP:
    sys.argv.remove("--app")
PREFIX = "app-v" if APP else "v"                                   # tag prefix
VERSION_FILE = os.path.join(ROOT, "android-app", "VERSION") if APP else os.path.join(ROOT, "VERSION")
TAG_RE = re.compile(r"^%s(\d+)\.(\d+)$" % re.escape(PREFIX))


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout


def released():
    """Every vX.Y tag, as (major, minor), oldest first."""
    out = []
    for t in git("tag", "-l", PREFIX + "*").split():
        m = TAG_RE.match(t)
        if m:
            out.append((int(m.group(1)), int(m.group(2))))
    return sorted(out)


def floor():
    """The lowest version the next release may have, from VERSION."""
    try:
        text = open(VERSION_FILE).read().strip()
    except FileNotFoundError:
        return (0, 1)
    m = re.match(r"^(\d+)\.(\d+)$", text)
    if not m:
        sys.exit("VERSION must hold a version like 0.4 or 1.0, not %r" % text)
    return (int(m.group(1)), int(m.group(2)))


def next_version():
    major, minor = floor()
    same = [mi for ma, mi in released() if ma == major]
    if same:
        minor = max(minor, max(same) + 1)
    if any(ma > major for ma, _ in released()):
        sys.exit("VERSION says %d.x but version %d.x is already released: raise VERSION"
                 % (major, max(ma for ma, _ in released())))
    return "%d.%d" % (major, minor)


def previous_tag():
    """The newest vX.Y tag in HEAD's history, or None before the first release."""
    try:
        return git("describe", "--tags", "--abbrev=0", "--match", PREFIX + "[0-9]*", "HEAD").strip() or None
    except subprocess.CalledProcessError:
        return None


# ------------------------------------------------------------------------------------------ notes

def drive_name(rev, path):
    try:
        return json.loads(git("show", "%s:%s" % (rev, path))).get("name") or os.path.basename(path)
    except (subprocess.CalledProcessError, ValueError):
        return os.path.basename(path)


def drive_changes(base):
    """(added, updated, removed) drive files since base, as (name, path) lists."""
    added, updated, removed = [], [], []
    if base is None:
        return added, updated, removed
    for line in git("diff", "--name-status", "--find-renames", base, "HEAD", "--", "drives/").splitlines():
        parts = line.split("\t")
        status, path = parts[0], parts[-1]
        if not path.endswith(".json"):
            continue
        if status.startswith("A"):
            added.append((drive_name("HEAD", path), path))
        elif status.startswith("D"):
            removed.append((drive_name(base, path), path))
        else:  # M, or R (renamed)
            updated.append((drive_name("HEAD", path), path))
    return added, updated, removed


# Where a commit is listed, by the first rule that matches one of its files.
SECTIONS = [
    ("Controller firmware", lambda f: f.startswith("esp32-firmware/vfd_controller/")
        and not f.endswith(("web_ui.h", "drive_def.h", "config.h"))),
    ("Web page", lambda f: f.endswith("vfd_controller/web_ui.h")),
    ("Tablet app", lambda f: f.startswith("android-app/")),
    ("Drive files", lambda f: f.startswith("drives/") or f.endswith(("drive_def.h", "tools/drive_tool.py"))),
    ("Settings", lambda f: f.endswith("vfd_controller/config.h")),
    ("Build and release", lambda f: f.startswith((".github/", "installer/")) or f in ("VERSION", "Makefile")
        or f.startswith("esp32-firmware/") and not f.startswith("esp32-firmware/test/")),
    ("Tools and tests", lambda f: f.startswith(("tools/", "esp32-firmware/test/"))),
    ("Documentation", lambda f: True),
]
SKIP = re.compile(r"^(Merge |Refresh embedded drive files)")


def commits(base):
    rng = ["%s..HEAD" % base] if base else ["HEAD"]
    paths = ["--", "android-app/"] if APP else []    # the app's notes: only commits that changed it
    out = []
    for line in git("log", "--reverse", "--no-merges", "--format=%H\x1f%s", *rng, *paths).splitlines():
        sha, subject = line.split("\x1f", 1)
        if SKIP.match(subject):
            continue
        files = [f for f in git("show", "--name-only", "--format=", sha).splitlines() if f]
        section = "Tablet app" if APP else next((name for name, rule in SECTIONS if any(rule(f) for f in files)),
                                                "Documentation")
        out.append((section, subject, sha))
    return out


def notes(version):
    base = previous_tag()
    lines = ["## What's new in %s" % version, ""]
    if base is None:
        lines += ["First numbered release.", ""]

    added, updated, removed = ([], [], []) if APP else drive_changes(base)
    for title, items in (("New drives", added), ("Updated drives", updated), ("Removed drives", removed)):
        if items:
            lines.append("### " + title)
            lines += ["- **%s** (`%s`)" % (name, path) for name, path in items]
            lines.append("")
    if base is None and not APP:
        names = sorted(drive_name("HEAD", p) for p in git("ls-files", "drives/*.json").split())
        lines += ["### Built-in drives"] + ["- " + n for n in names] + [""]

    by_section = {}
    for section, subject, sha in commits(base):
        by_section.setdefault(section, []).append("- %s (%s)" % (subject, sha[:7]))
    for name, _ in SECTIONS:
        if name in by_section:
            lines += ["### " + name] + by_section[name] + [""]
    if not by_section and not (added or updated or removed):
        lines += ["No changes since %s apart from the build." % base, ""]

    if APP:
        lines += [
            "### Installing",
            "Open this page on the tablet, tap **VFD-Control.apk** and open the download. It installs over the"
            " previous version and keeps your settings. The newest version is always at"
            " https://github.com/%s/releases/latest" % os.environ.get("GITHUB_REPOSITORY", "OWNER/REPO"),
        ]
        repo = os.environ.get("GITHUB_REPOSITORY")
        if base and repo:
            lines += ["", "All changes: https://github.com/%s/compare/%s...%s%s" % (repo, base, PREFIX, version)]
        return "\n".join(lines) + "\n"
    lines += [
        "### Installing",
        "- **New controller, or over USB:** flash `vfd-controller.bin` at address 0x0 (the browser installer"
        " does this), join the `VFD-Control` hotspot (password `vfd-setup`) and open the app or"
        " http://192.168.50.1:8080/ to set the token and hotspot password.",
        "- **Update over WiFi:** on the controller's web page, Setup, Firmware update: upload"
        " `vfd-controller-update.bin`. The motor must be stopped; settings are kept.",
    ]
    repo = os.environ.get("GITHUB_REPOSITORY")
    if base and repo:
        lines += ["", "All changes: https://github.com/%s/compare/%s...v%s" % (repo, base, version)]
    return "\n".join(lines) + "\n"


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "version"
    if cmd == "version":
        print(next_version())
    elif cmd == "current":
        r = released()
        print("%d.%d" % r[-1] if r else "")
    elif cmd == "notes":
        sys.stdout.write(notes(sys.argv[2] if len(sys.argv) > 2 else next_version()))
    elif cmd == "major":
        top = max([floor()[0]] + [ma for ma, _ in released()])
        with open(VERSION_FILE, "w") as f:
            f.write("%d.0\n" % (top + 1))
        print("%s is now %d.0: commit and push it, and the next %s release is %d.0."
              % (os.path.relpath(VERSION_FILE, ROOT), top + 1, "app" if APP else "firmware", top + 1))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
