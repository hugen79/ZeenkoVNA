#!/usr/bin/env bash
# Rebuild docs/USER-GUIDE-{ZH,EN}.pdf from the Markdown sources.
# Requires pandoc and weasyprint (and the Noto/DejaVu fonts used by user-guide.css).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$here"
for tool in pandoc weasyprint; do
    command -v "$tool" >/dev/null || { echo "error: $tool is required" >&2; exit 1; }
done
build() {
    local md="$1" pdf="$2"
    local html=".${md%.md}.html"
    pandoc "$md" -f markdown -t html5 -s --css user-guide.css \
        -M pagetitle="${md%.md}" -o "$html"
    weasyprint "$html" "$pdf"
    rm -f "$html"
    echo "built $pdf"
}
case "${1:-all}" in
    zh) build USER-GUIDE-ZH.md USER-GUIDE-ZH.pdf ;;
    en) build USER-GUIDE-EN.md USER-GUIDE-EN.pdf ;;
    all) build USER-GUIDE-ZH.md USER-GUIDE-ZH.pdf; build USER-GUIDE-EN.md USER-GUIDE-EN.pdf ;;
    *) echo "usage: $0 [zh|en|all]" >&2; exit 2 ;;
esac
