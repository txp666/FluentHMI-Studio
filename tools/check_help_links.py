#!/usr/bin/env python3
"""Verify local destinations and section links in the help and its online references."""

import re
from collections import Counter
from functools import lru_cache
from pathlib import Path
from urllib.parse import unquote, urlsplit


ROOT = Path(__file__).resolve().parents[1]
LINK = re.compile(r"\]\(\s*(?:<([^>]+)>|([^\s)]+))")
HTML_LINK = re.compile(r"""<a\b[^>]*\bhref=["']([^"']+)["']""")
HEADING = re.compile(r"^ {0,3}#{1,6}\s+(.+?)\s*#*\s*$")
EXPLICIT_ANCHOR = re.compile(r"""<a\b[^>]*\b(?:id|name)=["']([^"']+)["']""")
REFERENCE = re.compile(r'"([\w./-]+\.md(?:#[^"]+)?)"')


def prose_lines(path):
    fence = ""
    for index, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        start = line.lstrip()
        if start.startswith(("```", "~~~")):
            if not fence:
                fence = start[0]
            elif start[0] == fence:
                fence = ""
        elif not fence:
            yield index, line


@lru_cache(maxsize=None)
def anchors(path):
    names = set()
    occurrences = Counter()
    for _, line in prose_lines(path):
        names.update(EXPLICIT_ANCHOR.findall(line))
        heading = HEADING.match(line)
        if heading:
            name = re.sub(r"[^\w -]", "", heading[1].lower().strip()).replace(" ", "-")
            count = occurrences[name]
            occurrences[name] += 1
            names.add(f"{name}-{count}" if count else name)
    return names


def local_links():
    files = sorted((ROOT / "docs").rglob("*.md"))
    files += [ROOT / name for name in ("README.md", "README_zh.md", "examples/tutorials/README.md")]
    for path in files:
        for line_number, line in prose_lines(path):
            for match in LINK.finditer(line):
                yield path, path.parent, line_number, match[1] or match[2]
            for link in HTML_LINK.findall(line):
                yield path, path.parent, line_number, link

    source = ROOT / "src/runtime/field_help.cpp"
    for line_number, line in enumerate(source.read_text(encoding="utf-8").splitlines(), 1):
        for reference in REFERENCE.findall(line):
            yield source, ROOT / "docs", line_number, reference


def main():
    checked = 0
    errors = []
    for source, directory, line, link in local_links():
        url = urlsplit(link)
        if url.scheme or url.netloc:
            continue
        target = (directory / unquote(url.path)).resolve() if url.path else source
        if not target.exists():
            errors.append(f"{source.relative_to(ROOT)}:{line} missing file {link}")
        elif url.fragment and target.suffix == ".md" and unquote(url.fragment) not in anchors(target):
            errors.append(f"{source.relative_to(ROOT)}:{line} missing section {link}")
        checked += 1
    for error in errors:
        print(error)
    print(f"Checked {checked} local help links")
    return bool(errors)


if __name__ == "__main__":
    raise SystemExit(main())
