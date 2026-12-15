"""Render docs/vm-first-scaling-roadmap.md as a dependency-free PDF."""

from pathlib import Path
import re
import textwrap


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "docs" / "vm-first-scaling-roadmap.md"
OUTPUT = ROOT / "docs" / "vm-first-scaling-roadmap.pdf"
PAGE_W, PAGE_H = 595, 842
LEFT, RIGHT, TOP, BOTTOM = 48, 48, 790, 48


def clean_inline(text):
    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r"\1", text)
    return text.replace("**", "").replace("`", "")


def parse_blocks(markdown):
    blocks, paragraph = [], []

    def flush():
        if paragraph:
            blocks.append(("p", clean_inline(" ".join(paragraph))))
            paragraph.clear()

    for raw in markdown.splitlines():
        line = raw.strip()
        if not line or line == "---":
            flush()
            if not line:
                blocks.append(("space", ""))
        elif line.startswith("# "):
            flush()
            blocks.append(("title", clean_inline(line[2:])))
        elif line.startswith("## "):
            flush()
            blocks.append(("h2", clean_inline(line[3:])))
        elif line.startswith("### "):
            flush()
            blocks.append(("h3", clean_inline(line[4:])))
        elif line.startswith("- "):
            flush()
            blocks.append(("bullet", clean_inline(line[2:])))
        elif re.match(r"^\d+\.\s", line):
            flush()
            number, body = re.match(r"^(\d+)\.\s+(.*)$", line).groups()
            blocks.append(("number", f"{number}. {clean_inline(body)}"))
        else:
            paragraph.append(line)
    flush()
    return blocks


def pdf_text(text):
    escaped = []
    for byte in text.encode("cp1252", "replace"):
        if byte in (40, 41, 92):
            escaped.append("\\" + chr(byte))
        elif byte < 32 or byte > 126:
            escaped.append(f"\\{byte:03o}")
        else:
            escaped.append(chr(byte))
    return "(" + "".join(escaped) + ")"


def draw_text(commands, x, y, text, font, size, color):
    r, g, b = color
    commands.append(
        f"BT /{font} {size} Tf {r:.3f} {g:.3f} {b:.3f} rg "
        f"1 0 0 1 {x:.1f} {y:.1f} Tm {pdf_text(text)} Tj ET"
    )


def layout(blocks):
    pages, commands, y = [], [], TOP

    def next_page():
        nonlocal commands, y
        if commands:
            pages.append(commands)
        commands, y = [], TOP

    for kind, text in blocks:
        if kind == "space":
            y -= 5
            continue
        styles = {
            "title": ("F2", 22, 27, LEFT, (0.08, 0.22, 0.32), 0, 12),
            "h2": ("F2", 14, 18, LEFT, (0.08, 0.28, 0.40), 9, 4),
            "h3": ("F2", 11.5, 14, LEFT, (0.12, 0.19, 0.25), 6, 2),
            "bullet": ("F1", 9.5, 13, LEFT + 13, (0.08, 0.12, 0.16), 0, 2),
            "number": ("F1", 9.5, 13, LEFT + 13, (0.08, 0.12, 0.16), 0, 2),
            "p": ("F1", 9.7, 13.5, LEFT, (0.08, 0.12, 0.16), 0, 3),
        }
        font, size, leading, x, color, before, after = styles[kind]
        if kind == "bullet":
            text = "• " + text
        max_chars = max(22, int((PAGE_W - RIGHT - x) / (size * 0.51)))
        lines = textwrap.wrap(text, width=max_chars, break_long_words=True, break_on_hyphens=False) or [""]
        if y - before - len(lines) * leading - after < BOTTOM + 18:
            next_page()
        y -= before
        for line in lines:
            draw_text(commands, x, y, line, font, size, color)
            y -= leading
        y -= after

    if commands:
        pages.append(commands)
    for number, page in enumerate(pages, start=1):
        page.append("0.75 0.79 0.82 RG 48 35 m 547 35 l S")
        draw_text(page, 48, 22, "TinyOS VM-First Scaling Roadmap", "F1", 8, (0.38, 0.42, 0.46))
        draw_text(page, 515, 22, str(number), "F1", 8, (0.38, 0.42, 0.46))
    return pages


def write_pdf(pages):
    page_ids = [5 + i * 2 for i in range(len(pages))]
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: ("<< /Type /Pages /Kids [" + " ".join(f"{n} 0 R" for n in page_ids)
            + f"] /Count {len(pages)} >>").encode("ascii"),
        3: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
        4: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>",
    }
    for index, commands in enumerate(pages):
        page_id, stream_id = 5 + index * 2, 6 + index * 2
        stream = ("\n".join(commands) + "\n").encode("ascii")
        objects[page_id] = (
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {PAGE_W} {PAGE_H}] "
            f"/Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> /Contents {stream_id} 0 R >>"
        ).encode("ascii")
        objects[stream_id] = f"<< /Length {len(stream)} >>\nstream\n".encode("ascii") + stream + b"endstream"

    pdf = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = [0] * (max(objects) + 1)
    for object_id in range(1, max(objects) + 1):
        offsets[object_id] = len(pdf)
        pdf.extend(f"{object_id} 0 obj\n".encode("ascii"))
        pdf.extend(objects[object_id] + b"\nendobj\n")
    xref_offset = len(pdf)
    pdf.extend(f"xref\n0 {len(offsets)}\n0000000000 65535 f \n".encode("ascii"))
    for offset in offsets[1:]:
        pdf.extend(f"{offset:010d} 00000 n \n".encode("ascii"))
    pdf.extend(
        f"trailer\n<< /Size {len(offsets)} /Root 1 0 R /Info << /Title (TinyOS VM-First Scaling Roadmap) >> >>\n"
        f"startxref\n{xref_offset}\n%%EOF\n".encode("ascii")
    )
    OUTPUT.write_bytes(pdf)


if __name__ == "__main__":
    markdown = SOURCE.read_text(encoding="utf-8")
    pages = layout(parse_blocks(markdown))
    write_pdf(pages)
    result = OUTPUT.read_bytes()
    assert result.startswith(b"%PDF-1.4") and result.rstrip().endswith(b"%%EOF")
    assert all(f"Stage {n} ".encode("ascii") in result for n in range(13, 23))
    print(f"Wrote {OUTPUT} ({OUTPUT.stat().st_size} bytes, {len(pages)} pages).")
