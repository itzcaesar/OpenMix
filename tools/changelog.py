"""Prepare both OpenMix changelogs for a stable release, without committing them."""

import argparse
from pathlib import Path
import re
import subprocess


ROOT_LOG = Path("CHANGELOG.md")
SITE_LOG = Path("website/docs/docs/changelog.md")
VERSION = r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)"
HEADING = re.compile(rf"^## \[({VERSION})\] - (\d{{4}}-\d{{2}}-\d{{2}})$", re.M)
COMMIT_URL = "https://github.com/itzcaesar/OpenMix/commit/"


def git(*args):
    return subprocess.check_output(["git", *args]).decode("utf-8").rstrip("\n")


def plain_text(text):
    # Commit messages are data, not Markdown headings, HTML or MkDocs directives.
    text = text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    return re.sub(r"([\\`*_{}\[\]#!|~])", r"\\\1", text)


def description(body):
    """Keep paragraphs and list items, joining wrapped lines within each."""
    lines = []
    for line in body.splitlines():
        line = line.strip()
        if re.fullmatch(r"\[(?:skip ci|ci skip|no ci|skip actions|actions skip)\]", line, re.I):
            continue
        if re.match(r"^(Co-authored-by|Signed-off-by|Reviewed-by|skip-checks):", line, re.I):
            continue
        if re.match(r"^[-*+]\s+", line):
            lines.append("")
            line = line[2:].strip()
        lines.append(plain_text(line))
    return [" ".join(part.splitlines()) for part in re.split(r"\n{2,}", "\n".join(lines).strip()) if part]


def category(sha):
    paths = git("diff-tree", "--no-commit-id", "--name-only", "-r", "-z", sha).strip("\0").split("\0")
    if all(p.startswith(("website/", "docs/")) or p.endswith(".md") or p == "mkdocs.yml" for p in paths):
        return "Documentation"
    if all(p.startswith("tests/") for p in paths):
        return "Testing"
    if all(p.startswith(("tools/", ".github/", "tests/")) for p in paths):
        return "Release tools"
    return "Mixer changes"


def entries(previous, tag, documented):
    # NUL separators keep multiline descriptions and empty bodies intact.
    log = git("log", "--no-merges", "--topo-order", "-z", "--format=%H%x00%s%x00%b",
              f"{previous}..{tag}", "--")
    fields = log.removesuffix("\0").split("\0") if log else []
    for i in range(0, len(fields), 3):
        sha, subject, body = fields[i:i + 3]
        if sha in documented or re.search(rf"^OpenMix-Changelog: v{VERSION}$", body, re.M):
            continue
        title = plain_text(subject) or "Untitled change"
        link = f"[`{sha[:7]}`]({COMMIT_URL}{sha})"
        yield category(sha), title, link, description(body)


def format_sections(changes):
    # Lead with one linked headline. Keep maintenance and guide updates
    # separate, even when the latest commit before the tag only changed docs.
    groups = {}
    for group, title, link, paragraphs in changes:
        groups.setdefault(group, []).append((title, link, paragraphs))
    sections = []
    for group in ("Mixer changes", "Testing", "Documentation", "Release tools"):
        if group not in groups:
            continue
        items = groups[group]
        if not sections:
            title, link, paragraphs = items.pop(0)
            sections.append(f"### {title} · {link}")
            if paragraphs:
                sections.append(paragraphs[0])
            if len(paragraphs) > 1:
                sections.append("\n".join(f"- {line}" for line in paragraphs[1:]))
        if items:
            sections.append(f"### {group}")
            bullets = []
            for title, link, paragraphs in items:
                label = title if title.endswith((".", "!", "?")) else title + "."
                detail = paragraphs[0] + " " if paragraphs else ""
                bullets.append(f"- **{label}** {detail}{link}")
                bullets.extend(f"- {line}" for line in paragraphs[1:])
            sections.append("\n".join(bullets))
    return sections


def prepare(tag, expected_sha=None):
    if not re.fullmatch("v" + VERSION, tag):
        raise ValueError("Expected a stable tag such as v1.0.1")
    target = git("rev-parse", "--verify", f"refs/tags/{tag}^{{commit}}")
    if expected_sha and expected_sha != target:
        raise ValueError(f"{tag} no longer points to the tested commit")
    git("merge-base", "--is-ancestor", target, "HEAD")
    original = ROOT_LOG.read_text(encoding="utf-8")
    first = HEADING.search(original)
    if not first or not original.startswith("# Changelog\n"):
        raise ValueError("Missing published release in CHANGELOG.md")

    # Use the last recorded release, not an arbitrary tag left by a failed build.
    previous = "v" + first[1]
    if tag == previous:
        print(f"{tag} is already recorded")
        return
    if tuple(map(int, tag[1:].split("."))) < tuple(map(int, first[1].split("."))):
        raise ValueError(f"{tag} is older than {previous}")
    git("merge-base", "--is-ancestor", f"refs/tags/{previous}^{{commit}}", target)
    date = git("for-each-ref", "--format=%(creatordate:short)", f"refs/tags/{tag}")

    # Carry any hand-written updates above the first release into the new entry
    # once, retaining their descriptions instead of listing those commits twice.
    pending = original[len("# Changelog\n"):first.start()].strip()
    documented = set(re.findall(re.escape(COMMIT_URL) + r"([0-9a-f]{40})", pending))
    sections = format_sections(entries(previous, tag, documented))
    if pending:
        sections.append(re.sub(r"^##", "###", pending, flags=re.M))
    if not sections:
        raise ValueError(f"No changes between {previous} and {tag}")
    content = "\n\n".join(sections)
    updated = f"# Changelog\n\n## [{tag[1:]}] - {date}\n\n{content}\n\n{original[first.start():]}"
    site = HEADING.sub(r"## \1 (\2)", updated)
    ROOT_LOG.write_text(updated, encoding="utf-8", newline="\n")
    SITE_LOG.write_text(site, encoding="utf-8", newline="\n")
    print(f"Prepared changelogs for {previous}..{tag}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("--expected-sha")
    args = parser.parse_args()
    prepare(args.tag, args.expected_sha)
