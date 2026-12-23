#!/usr/bin/env bash
# Publish the current commit to the public repository as ONE fresh commit, with none of this
# repository's history (old commits held personal settings). Run once, from a clean checkout:
#
#   tools/make_public.sh https://github.com/<you>/esp32-vfd-controller.git
#
# Leaves out paths that must not be published (manufacturer manuals). Author is your GitHub
# no-reply address unless PUBLIC_EMAIL is set. DRY_RUN=1 builds the commit in a temp folder and
# prints where, without pushing.
set -euo pipefail
REPO="${1:?usage: tools/make_public.sh <public repo URL>}"
NAME="${PUBLIC_NAME:-secretsquirell}"
EMAIL="${PUBLIC_EMAIL:-secretsquirell@users.noreply.github.com}"
EXCLUDE=("drives/Drive Manuals")

cd "$(git rev-parse --show-toplevel)"
if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
  echo "Commit or stash your changes first." >&2; exit 1
fi
tmp="$(mktemp -d)"
git archive HEAD | tar -x -C "$tmp"
for p in "${EXCLUDE[@]}"; do rm -rf "${tmp:?}/$p"; done
if [[ -e "$tmp/esp32-firmware/vfd_controller/secrets.h" ]]; then echo "secrets.h is tracked: stop" >&2; exit 1; fi

cd "$tmp"
git init -q -b main
git add -A
git -c user.name="$NAME" -c user.email="$EMAIL" commit -q -m "ESP32 Modbus controller for VFDs, with Android app and web page"
echo "Public tree: $(git ls-files | wc -l) files in $tmp"
if [[ "${DRY_RUN:-}" == 1 ]]; then echo "DRY_RUN: not pushed"; exit 0; fi
git remote add origin "$REPO"
git push -u origin main
echo "Pushed to $REPO"
