"""Find the best matching section of each handbook article in the working tree."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
if __name__ == "__main__":
    sys.path.insert(0, str(ROOT / "scripts/build"))

import docs_history as history  # noqa: E402
from docs_links import PORTAL  # noqa: E402


def publication(root: Path) -> dict:
    return json.loads((root / "build-system/docs-publication.json").read_bytes())


def sources(root: Path, scope: str):
    plan = publication(root)
    if scope == "internal":
        for folder in plan["internal_roots"]:
            yield from sorted((root / folder).rglob("*.md"))
        return
    for site in plan["public_sites"]:
        book = root / site["root"]
        for file in sorted(book.rglob("*.md")):
            path = file.relative_to(book).as_posix()
            if path.startswith("editorial/"):
                continue
            archived = site["site_path"] == "." and history.is_record(path)
            if archived == (scope == "history"):
                yield file


def current_articles(root: Path) -> dict[Path, str]:
    """Resolve both local links and links to a sibling book without going online."""
    books = {site["site_path"]: root / site["root"] for site in publication(root)["public_sites"]}
    result = {}
    for index in history.INDEXES:
        file = books["."] / index
        for row in history.ROW.finditer(file.read_text(encoding="utf-8")):
            path, mark, anchor = row["article"].partition("#")
            if path.startswith(PORTAL):
                relative = path.removeprefix(PORTAL)
                site, _, name = relative.partition("/")
                page = books[site] / name if site in books else books["."] / relative
                # A topic.md can have an adjacent topic/ directory of illustrations.
                index_page = page / "index.md"
                article = index_page if index_page.is_file() else page.with_name(page.name + ".md")
            else:
                article = (file.parent / path).resolve()
            result[(file.parent / row["note"]).resolve()] = article.relative_to(root).as_posix() + mark + anchor
    return result


def fold(text: str) -> str:
    return text.casefold().replace("ё", "е")


def words(query: str) -> list[str]:
    parts = (s.strip(".:") for s in re.findall(r"[\w+#.:-]+", fold(query)))
    return list(dict.fromkeys(s for s in parts if re.search(r"\w", s)))


def stem(term: str) -> str:
    if not re.fullmatch("[а-я]{5,}", term):
        return term
    root = re.sub(
        r"(?:иями|ами|ями|ому|ему|ого|его|ыми|ими|ой|ом|ем|ия|ий|ие|ию|ая|ые|ый|ей|ую|ых|им|ям|ах|ях|ов|ам|юю|[ьыауеиояю])$",
        "", term,
    )
    return root if len(root) >= 4 else term


HEADING = re.compile(r"^#{1,6}\s+(.+?)(?:\s+\{#[^}]+\})?\s*$")
LINK = re.compile(r"\[([^\]]*)\]\([^)]+\)|</?[a-zA-Z][^>]*>")
FENCE = re.compile(r"^ {0,3}(`{3,}|~{3,})")
INLINE = re.compile(r"`([^`\n]+)`")


def sections(text: str):
    """Keep Markdown line numbers. A shell/Python comment is not a section."""
    heading, start, fence = "", 1, ""
    body = []
    for line, raw in enumerate(text.splitlines(), 1):
        marker = FENCE.match(raw)
        if fence:
            if marker and raw.strip().startswith(fence) and not raw.strip().strip(fence[0]):
                fence = ""
            else:
                body.append(raw.replace("`", ""))
        elif marker:
            fence = marker[1]
        elif match := HEADING.match(raw):
            if heading:
                yield start, heading, body
            heading, start, body = LINK.sub(r"\1", match[1]).replace("`", ""), line, []
        else:
            body.append(LINK.sub(r"\1", raw))
    if heading or body:
        yield start, heading, body


@dataclass(frozen=True)
class Hit:
    score: float
    path: Path
    line: int
    title: str
    excerpt: str


def snippet(lines: list[str], query: str, roots: list[str], headings: str) -> str:
    """Keep the answer in its own paragraph, even next to a table or code sample."""
    text = "\n".join(lines).replace("`", "").replace("**", "")
    text = re.sub(r"(?m)^\|(?: *:?-+:? *\|)+ *$", "", text)
    paragraphs = [" ".join(p.split()).strip(" |") for p in re.split(r"\n\s*\n|\n(?=\|)", text.strip())]
    paragraph = paragraphs[0]
    at = 0
    # A question answered by the heading needs the lead, even when the words
    # are not consecutive. For a table, prefer the row over its column names.
    heading_match = sum(term in headings for term in roots)
    if text.lstrip().startswith("|") or heading_match * 2 < len(roots):
        # If the words span several paragraphs, show the closest match.
        def relevance(value: str):
            body = fold(value)
            return query in body, sum(term in body for term in roots)

        paragraph = max(paragraphs, key=relevance)
        body = fold(paragraph)
        at = body.find(query)
        if at < 0:
            at = min((body.index(t) for t in roots if t in body), default=0)
    start = max(0, at - 60) if len(paragraph) > 180 else 0
    if start and (space := paragraph.find(" ", start, at)) >= 0:
        start = space + 1
    end = start + 180
    if end < len(paragraph) and (space := paragraph.rfind(" ", start + 135, end)) >= 0:
        end = space
    return ("… " if start else "") + paragraph[start:end].strip() + (" …" if end < len(paragraph) else "")


def search(root: Path, query: str, scope: str = "current") -> list[Hit]:
    query = " ".join(fold(query).split())
    terms = words(query)
    if not terms:
        raise ValueError("Введите имя, команду или слова из статьи.")
    roots = [stem(t) for t in terms]
    whole = [re.compile(r"(?<!\w)" + re.escape(t) + r"(?!\w)") for t in terms]
    hits = []
    for path in sources(root, scope):
        text = path.read_text(encoding="utf-8").replace(r"\#", "#")
        raw = fold(text)
        if not all(token in raw for token in roots):
            continue
        boost = re.match(r"---\s+search:\s+boost:\s+([\d.]+)\s+---", text)
        weight = float(boost[1]) if boost else 1
        best = None
        title = ""
        for line, heading, lines in sections(text):
            title = title or heading
            label = title if heading == title else f"{title} › {heading}"
            headings = fold(label)
            body = " ".join(" ".join(lines).split())
            content = fold(body)
            if not all(t in content or t in headings for t in roots):
                continue
            inline = " ".join(dict.fromkeys(INLINE.findall(content)))
            score = 0
            for term, pattern in zip(terms, whole, strict=True):
                count = len(pattern.findall(content))
                score += 20 if pattern.search(headings) else 10 if term in headings else 0
                score += 8 + min(4, count) if count else 4 if term in content else 1
                if matches := pattern.findall(inline):
                    score += 4 + 2 * min(4, len(matches))
            plain = content.replace("`", "")
            # A section opening with the phrase usually explains it. A directory
            # of links may also repeat the phrase verbatim in a table.
            if plain.startswith(query):
                score += 20 if len(terms) > 1 else 3
            if query in headings:
                score += 55 if query in fold(title) else 45
                if heading == title and len(terms) > 1:
                    score += 25
            if len(terms) > 1 and query in plain:
                score += 28
            score = 250 if query == fold(title) else score * weight
            if best is None or score > best.score:
                best = Hit(score, path, line, label, snippet(lines, query, roots, headings))
        if best:
            hits.append(best)
    return sorted(hits, key=lambda hit: -hit.score)


def main() -> None:
    parser = argparse.ArgumentParser(
        prog="task docs:search --", allow_abbrev=False,
        description="Поиск по пяти книгам Termin в рабочей копии без сборки сайта.",
        epilog="Например, task docs:search -- загрузка сцены",
    )
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--history", dest="scope", action="store_const", const="history",
                       help="только история, со ссылкой на действующую статью")
    scope.add_argument("--internal", dest="scope", action="store_const", const="internal",
                       help="только внутренние документы пакетов")
    parser.add_argument("-n", "--limit", type=int, default=5, help="максимум статей (по умолчанию 5)")
    parser.add_argument("query", nargs="+", help="имя, команда или слова из одного раздела")
    args = parser.parse_args()
    if args.limit < 1:
        parser.error("--limit должен быть положительным числом")
    try:
        hits = search(ROOT, " ".join(args.query), args.scope or "current")
        references = current_articles(ROOT) if args.scope == "history" else {}
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if not hits:
        print("Совпадений нет. Попробуйте имя из кода или меньше слов.")
    for hit in hits[:args.limit]:
        print(f"{hit.path.relative_to(ROOT).as_posix()}:{hit.line}  {hit.title}")
        if hit.excerpt:
            print("  " + hit.excerpt)
        if hit.path in references:
            print("  В справочнике → " + references[hit.path])
    if len(hits) > args.limit:
        print(f"Показано {args.limit} из {len(hits)}. Уточните запрос или увеличьте --limit.")


if __name__ == "__main__":
    main()
