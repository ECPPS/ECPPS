"""Generate the GitHub release body for a compiler nightly."""

import json
import os
import re
import subprocess
import sys
from typing import TypedDict, cast


class Release(TypedDict):
    prerelease: bool
    draft: bool
    published_at: str | None
    tag_name: str
    id: int


class Label(TypedDict):
    name: str


class PullRequest(TypedDict):
    merged_at: str | None
    merge_commit_sha: str | None
    number: int
    labels: list[Label]
    body: str | None


def git(*args: str) -> str:
    return subprocess.check_output(["git", *args], text=True, encoding="utf-8")


def api_pages(endpoint: str) -> list[object]:
    output = subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp", endpoint], text=True, encoding="utf-8"
    )
    pages = cast(list[list[object]], json.loads(output))
    return [item for page in pages for item in page]


def previous_nightly(repo: str, current_tag: str) -> str | None:
    releases = cast(list[Release], api_pages(f"repos/{repo}/releases?per_page=100"))
    nightlies = (
        release for release in releases
        if release["prerelease"] and not release["draft"] and release["published_at"]
        and release["tag_name"].startswith("nightly-") and release["tag_name"] != current_tag
    )
    latest = max(nightlies, key=lambda release: (release["published_at"] or "", release["id"]), default=None)
    return latest["tag_name"] if latest else None


def markdown(text: str) -> str:
    return re.sub(r"([!-/:-@\[-`{-~])", r"\\\1", text)


def release_note(body: str) -> str:
    body = body.replace("\r\n", "\n")
    match = re.search(r"(?ims)^```release-notes?[ \t]*\n(.*?)^```[ \t]*$", body)
    if not match:
        match = re.search(r"(?ims)^#{1,6}[ \t]+release notes?[ \t]*\n(.*?)(?=^#{1,6}[ \t]|\Z)", body)
    if not match:
        return ""
    note = re.sub(r"<!--.*?-->", "", match[1], flags=re.DOTALL)
    note = " ".join(note.split())
    return "" if note.lower() in {"none", "n/a", "no release note"} else note


def category(labels: set[str], subject: str) -> str:
    if labels & {"breaking", "breaking change", "breaking changes", "migration", "security"} or re.match(
        r"^\w+(?:\([^)]*\))?!:", subject
    ):
        return "Important changes"
    if labels & {"enhancement", "feature", "new feature"} or re.match(r"^feat(?:\([^)]*\))?:", subject):
        return "Features"
    if labels & {"bug", "bugfix", "fix"} or re.match(r"^fix(?:\([^)]*\))?:|^fix\b", subject, re.I):
        return "Fixes"
    return "Other changes"


def changelog(repo: str, web_url: str, source: str, tag: str) -> str:
    baseline = previous_nightly(repo, tag)
    base_sha = git("rev-parse", "--verify", f"refs/tags/{baseline}^{{commit}}").strip() if baseline else None
    revision = f"{base_sha}..{source}" if base_sha else source
    history = git("log", "--topo-order", "--format=%H%x09%s", revision, "--").splitlines()
    sections: dict[str, list[str]] = {
        name: [] for name in ("Important changes", "Features", "Fixes", "Other changes")
    }
    lookup_failed = False

    for line in history:
        sha, subject = line.split("\t", 1)
        pr: PullRequest | None = None
        if not lookup_failed:
            try:
                prs = cast(list[PullRequest], api_pages(f"repos/{repo}/commits/{sha}/pulls?per_page=100"))
                pr = next((item for item in prs if item["merged_at"] and item["merge_commit_sha"] == sha), None)
            except subprocess.CalledProcessError:
                print("PR lookup failed. Using commit subjects for the remaining history.", file=sys.stderr)
                lookup_failed = True

        commit = f"[{sha[:12]}]({web_url}/commit/{sha})"
        if pr is None:
            sections[category(set(), subject)].append(f"- {markdown(subject or '(no subject)')} ({commit})")
            continue

        number = pr["number"]
        labels = {re.sub(r"[-_]+", " ", label["name"].lower()) for label in pr["labels"]}
        summary = release_note(pr["body"] or "") or subject
        sections[category(labels, subject)].append(
            f"- {markdown(summary or '(no subject)')} ([#{number}]({web_url}/pull/{number}), {commit})"
        )

    lines = ["## Nightly changelog", ""]
    if base_sha:
        lines += [f"[Compare with {baseline}]({web_url}/compare/{base_sha}...{source})", ""]
    else:
        lines += ["First published nightly. Includes all history reachable from this build.", ""]
    if not history:
        lines.append("No new commits since the previous published nightly.")
    for name, entries in sections.items():
        if entries:
            lines += [f"### {name}", "", *entries, ""]
    return "\n".join(lines).rstrip() + "\n"


if __name__ == "__main__":
    repository = os.environ["GITHUB_REPOSITORY"]
    repository_url = f"{os.environ['GITHUB_SERVER_URL']}/{repository}"
    print(changelog(repository, repository_url, sys.argv[1], sys.argv[2]), end="")
