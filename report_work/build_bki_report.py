from __future__ import annotations

import math
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont
from docx import Document
from docx.enum.table import WD_ALIGN_VERTICAL, WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Pt, RGBColor


ROOT = Path(r"D:\BKI26\Recognize-signlanguage-ver2")
WORK = ROOT / "report_work"
OUT = ROOT / "output"
CONTENT = WORK / "BKI_REPORT_CONTENT.md"
DOCX = OUT / "BKI2026_AURA_Grand_Final_Report.docx"
PHOTO = ROOT / "thesis" / "img" / "hardware.png"
SCHEMATIC = ROOT / "thesis" / "img" / "hardware_schematic.png"
DISPLAY = ROOT / "thesis" / "img" / "main_display.png"
ARCH = WORK / "aura_architecture.png"
FINANCE = WORK / "aura_finance.png"
PILOT = WORK / "aura_pilot.png"

NAVY = "0B1F33"
NAVY2 = "163A5F"
ORANGE = "F28C28"
TEAL = "118A7E"
GREEN = "2E7D32"
RED = "B3261E"
INK = "1F2937"
MUTED = "5E6B78"
PALE = "F4F6F9"
PALE_BLUE = "EAF2F8"
PALE_ORANGE = "FFF3E4"
PALE_TEAL = "E8F5F2"
WHITE = "FFFFFF"
GRID = "C9D2DC"


def rgb(v):
    return RGBColor.from_string(v)


def set_font(run, size=10.5, bold=False, color=INK, italic=False, name="Calibri"):
    run.font.name = name
    run._element.get_or_add_rPr().rFonts.set(qn("w:eastAsia"), name)
    run.font.size = Pt(size)
    run.bold = bold
    run.italic = italic
    run.font.color.rgb = rgb(color)


def shade(cell, fill):
    pr = cell._tc.get_or_add_tcPr()
    shd = pr.find(qn("w:shd"))
    if shd is None:
        shd = OxmlElement("w:shd")
        pr.append(shd)
    shd.set(qn("w:fill"), fill)


def margins(cell, top=85, start=105, bottom=85, end=105):
    pr = cell._tc.get_or_add_tcPr()
    mar = pr.find(qn("w:tcMar"))
    if mar is None:
        mar = OxmlElement("w:tcMar")
        pr.append(mar)
    for name, value in (("top", top), ("start", start), ("bottom", bottom), ("end", end)):
        node = mar.find(qn("w:" + name))
        if node is None:
            node = OxmlElement("w:" + name)
            mar.append(node)
        node.set(qn("w:w"), str(value))
        node.set(qn("w:type"), "dxa")


def borders(cell, color=GRID, size=4):
    pr = cell._tc.get_or_add_tcPr()
    root = pr.find(qn("w:tcBorders"))
    if root is None:
        root = OxmlElement("w:tcBorders")
        pr.append(root)
    for edge in ("top", "bottom", "left", "right"):
        node = root.find(qn("w:" + edge))
        if node is None:
            node = OxmlElement("w:" + edge)
            root.append(node)
        node.set(qn("w:val"), "single")
        node.set(qn("w:sz"), str(size))
        node.set(qn("w:color"), color)


def accent_border(cell, color, size=34):
    """Draw a strong left rule without spending a whole table column on it."""
    pr = cell._tc.get_or_add_tcPr()
    root = pr.find(qn("w:tcBorders"))
    if root is None:
        root = OxmlElement("w:tcBorders")
        pr.append(root)
    left = root.find(qn("w:left"))
    if left is None:
        left = OxmlElement("w:left")
        root.append(left)
    left.set(qn("w:val"), "single")
    left.set(qn("w:sz"), str(size))
    left.set(qn("w:color"), color)


def fixed_table(table):
    table.autofit = False
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    pr = table._tbl.tblPr
    layout = pr.find(qn("w:tblLayout"))
    if layout is None:
        layout = OxmlElement("w:tblLayout")
        pr.append(layout)
    layout.set(qn("w:type"), "fixed")
    ind = pr.find(qn("w:tblInd"))
    if ind is None:
        ind = OxmlElement("w:tblInd")
        pr.append(ind)
    ind.set(qn("w:w"), "120")
    ind.set(qn("w:type"), "dxa")


def keep(row, header=False):
    pr = row._tr.get_or_add_trPr()
    no_split = OxmlElement("w:cantSplit")
    pr.append(no_split)
    if header:
        h = OxmlElement("w:tblHeader")
        h.set(qn("w:val"), "true")
        pr.append(h)


def page_field(p):
    r = p.add_run()
    begin = OxmlElement("w:fldChar")
    begin.set(qn("w:fldCharType"), "begin")
    instr = OxmlElement("w:instrText")
    instr.set(qn("xml:space"), "preserve")
    instr.text = " PAGE "
    sep = OxmlElement("w:fldChar")
    sep.set(qn("w:fldCharType"), "separate")
    end = OxmlElement("w:fldChar")
    end.set(qn("w:fldCharType"), "end")
    r._r.extend([begin, instr, sep, end])


def alt(shape, title, desc):
    shape._inline.docPr.set("title", title)
    shape._inline.docPr.set("descr", desc)


def hyperlink(p, text, url):
    rid = p.part.relate_to(
        url,
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink",
        is_external=True,
    )
    link = OxmlElement("w:hyperlink")
    link.set(qn("r:id"), rid)
    run = OxmlElement("w:r")
    pr = OxmlElement("w:rPr")
    c = OxmlElement("w:color")
    c.set(qn("w:val"), NAVY2)
    u = OxmlElement("w:u")
    u.set(qn("w:val"), "single")
    pr.extend([c, u])
    run.append(pr)
    t = OxmlElement("w:t")
    t.text = text
    run.append(t)
    link.append(run)
    p._p.append(link)


def configure(doc):
    sec = doc.sections[0]
    sec.page_width = Inches(8.5)
    sec.page_height = Inches(11)
    sec.top_margin = Inches(0.84)
    sec.bottom_margin = Inches(0.78)
    sec.left_margin = Inches(1)
    sec.right_margin = Inches(1)
    sec.header_distance = Inches(0.35)
    sec.footer_distance = Inches(0.34)
    sec.different_first_page_header_footer = True

    normal = doc.styles["Normal"]
    normal.font.name = "Calibri"
    normal._element.rPr.rFonts.set(qn("w:eastAsia"), "Calibri")
    normal.font.size = Pt(10.2)
    normal.font.color.rgb = rgb(INK)
    normal.paragraph_format.space_after = Pt(5)
    normal.paragraph_format.line_spacing = 1.18
    for name, size, color, before, after in (
        ("Title", 27, NAVY, 0, 8),
        ("Subtitle", 13, MUTED, 0, 10),
        ("Heading 1", 16, NAVY, 16, 8),
        ("Heading 2", 13, NAVY2, 12, 6),
        ("Heading 3", 11.5, TEAL, 8, 4),
        ("Caption", 8.5, MUTED, 2, 8),
    ):
        st = doc.styles[name]
        st.font.name = "Calibri"
        st._element.rPr.rFonts.set(qn("w:eastAsia"), "Calibri")
        st.font.size = Pt(size)
        st.font.color.rgb = rgb(color)
        st.font.bold = name.startswith("Heading") or name == "Title"
        st.paragraph_format.space_before = Pt(before)
        st.paragraph_format.space_after = Pt(after)
        st.paragraph_format.keep_with_next = True
        st.paragraph_format.keep_together = True
    for name in ("List Bullet", "List Bullet 2", "List Number"):
        st = doc.styles[name]
        st.font.name = "Calibri"
        st._element.rPr.rFonts.set(qn("w:eastAsia"), "Calibri")
        st.font.size = Pt(9.9)
        st.paragraph_format.space_after = Pt(3)
        st.paragraph_format.line_spacing = 1.15

    hp = sec.header.paragraphs[0]
    hp.alignment = WD_ALIGN_PARAGRAPH.RIGHT
    hr = hp.add_run("A.U.R.A.  /  BKI 2026 GRAND FINAL")
    set_font(hr, 8, True, NAVY2)
    hpPr = hp._p.get_or_add_pPr()
    pbdr = OxmlElement("w:pBdr")
    bottom = OxmlElement("w:bottom")
    bottom.set(qn("w:val"), "single")
    bottom.set(qn("w:sz"), "14")
    bottom.set(qn("w:color"), ORANGE)
    pbdr.append(bottom)
    hpPr.append(pbdr)
    fp = sec.footer.paragraphs[0]
    fp.alignment = WD_ALIGN_PARAGRAPH.CENTER
    fr = fp.add_run("A.U.R.A. • Grand Final startup dossier • 22 August 2026  |  ")
    set_font(fr, 7.5, color=MUTED)
    page_field(fp)


def section_banner(doc, num, title, subtitle=""):
    # A paragraph banner (instead of a table) paginates reliably and can stay
    # with the first element of its chapter during Word/PDF export.
    p = doc.add_paragraph(style="Heading 1")
    p.paragraph_format.keep_with_next = True
    p.paragraph_format.keep_together = True
    p.paragraph_format.space_before = Pt(10)
    p.paragraph_format.space_after = Pt(10)
    p.paragraph_format.line_spacing = 1.42
    p.paragraph_format.left_indent = Inches(0.12)
    p.paragraph_format.right_indent = Inches(0.04)
    ppr = p._p.get_or_add_pPr()
    shd = OxmlElement("w:shd")
    shd.set(qn("w:fill"), NAVY)
    ppr.append(shd)
    pbdr = OxmlElement("w:pBdr")
    left = OxmlElement("w:left")
    left.set(qn("w:val"), "single")
    left.set(qn("w:sz"), "32")
    left.set(qn("w:space"), "10")
    left.set(qn("w:color"), ORANGE)
    pbdr.append(left)
    ppr.append(pbdr)
    set_font(p.add_run(num), 18, True, ORANGE)
    set_font(p.add_run("    " + title), 15, True, WHITE)
    if subtitle:
        r = p.add_run()
        r.add_break()
        set_font(p.add_run(subtitle), 8.5, color="D7E3EF")


def callout(doc, title, body, kind="note"):
    color, fill = {
        "note": (TEAL, PALE_TEAL),
        "warn": (ORANGE, PALE_ORANGE),
        "risk": (RED, PALE_ORANGE),
        "dark": (ORANGE, NAVY),
    }[kind]
    t = doc.add_table(rows=1, cols=1)
    fixed_table(t)
    t.columns[0].width = Inches(6.38)
    b = t.rows[0].cells[0]
    b.width = Inches(6.38)
    keep(t.rows[0])
    shade(b, fill)
    accent_border(b, color)
    margins(b, 105, 155, 105, 130)
    p = b.paragraphs[0]
    p.paragraph_format.space_after = Pt(2)
    set_font(p.add_run(title), 10.5, True, WHITE if kind == "dark" else NAVY)
    p = b.add_paragraph()
    p.paragraph_format.space_after = Pt(0)
    p.paragraph_format.line_spacing = 1.15
    set_font(p.add_run(body), 9.1, color=WHITE if kind == "dark" else INK)
    doc.add_paragraph().paragraph_format.space_after = Pt(0)


def table(doc, headers, rows):
    n = len(headers)
    t = doc.add_table(rows=1, cols=n)
    fixed_table(t)
    usable = 6.38
    weights = {
        2: [1.65, 4.73],
        3: [1.40, 2.52, 2.46],
        4: [1.28, 1.70, 1.70, 1.70],
        5: [1.20, 1.30, 1.30, 1.30, 1.28],
    }.get(n, [usable / n] * n)
    if n == 2 and headers[0].startswith(("Strengths", "Opportunities")):
        weights = [3.19, 3.19]
    hdr = t.rows[0]
    keep(hdr, True)
    for i, cell in enumerate(hdr.cells):
        cell.width = Inches(weights[i])
        shade(cell, NAVY2)
        borders(cell, WHITE, 3)
        margins(cell, 90, 95, 90, 95)
        cell.vertical_alignment = WD_ALIGN_VERTICAL.CENTER
        p = cell.paragraphs[0]
        p.alignment = WD_ALIGN_PARAGRAPH.CENTER
        p.paragraph_format.space_after = Pt(0)
        set_font(p.add_run(headers[i]), 8.3, True, WHITE)
    for ridx, row in enumerate(rows):
        tr = t.add_row()
        keep(tr)
        for i, cell in enumerate(tr.cells):
            cell.width = Inches(weights[i])
            shade(cell, PALE if ridx % 2 else WHITE)
            borders(cell)
            margins(cell)
            cell.vertical_alignment = WD_ALIGN_VERTICAL.CENTER
            p = cell.paragraphs[0]
            p.paragraph_format.space_after = Pt(0)
            p.paragraph_format.line_spacing = 1.05
            set_font(p.add_run(row[i]), 8.1, i == 0, INK)
    doc.add_paragraph().paragraph_format.space_after = Pt(0)


def caption(doc, text):
    p = doc.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    p.paragraph_format.space_before = Pt(2)
    p.paragraph_format.space_after = Pt(8)
    set_font(p.add_run(text), 8.4, color=MUTED, italic=True)


def add_figure(doc, key):
    mapping = {
        "ARCH": (ARCH, 6.32, "AURA bidirectional architecture", "Diagram of the local gesture-to-speech path and the cloud-assisted speech-to-text/animation return path.", "Figure 1. AURA’s edge-first bidirectional architecture."),
        "SCHEMATIC": (SCHEMATIC, 6.30, "AURA hardware topology", "Five flex sensors connect to a secondary controller, which sends data to the ESP32-S3 AMOLED unit.", "Figure 2. Current prototype hardware topology."),
        "DISPLAY": (DISPLAY, 3.55, "AURA AMOLED prototype", "Close-up of the glove-mounted AMOLED displaying live sensor values.", "Figure 3. Current wearable hardware and AMOLED interaction surface."),
        "FINANCE": (FINANCE, 6.20, "Illustrative financial path", "Bar chart of revenue and EBITDA for the three-year base-case scenario.", "Figure 4. Illustrative three-year operating path; hypotheses, not guarantees."),
        "PILOT": (PILOT, 6.25, "Evidence-gated pilot funnel", "Four stages from discovery through regional launch with evidence gates.", "Figure 5. Scale follows evidence; free distribution is not product-market fit."),
    }
    path, width, title, desc, cap = mapping[key]
    p = doc.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    shape = p.add_run().add_picture(str(path), width=Inches(width))
    alt(shape, title, desc)
    caption(doc, cap)


def add_photo_cover(doc):
    t = doc.add_table(rows=1, cols=2)
    fixed_table(t)
    t.columns[0].width = Inches(3.65)
    t.columns[1].width = Inches(2.73)
    a, b = t.rows[0].cells
    shade(a, NAVY)
    shade(b, PALE)
    for c in (a, b):
        margins(c, 250, 220, 250, 220)
    p = a.paragraphs[0]
    set_font(p.add_run("BKI 2026"), 12, True, ORANGE)
    p = a.add_paragraph()
    p.paragraph_format.space_after = Pt(2)
    set_font(p.add_run("A.U.R.A."), 34, True, WHITE)
    p = a.add_paragraph()
    set_font(p.add_run("ADVANCED UNIT &\nRESPONSIVE ACCESSORY"), 14, True, "D7E3EF")
    p = a.add_paragraph()
    set_font(p.add_run("Standalone, bidirectional wearable communication assistant"), 16, True, WHITE)
    p = a.add_paragraph()
    set_font(p.add_run("GRAND FINAL • UNIVERSITY CATEGORY"), 10, True, ORANGE)
    p = a.add_paragraph()
    set_font(p.add_run("Architecture • market feasibility • competitive advantage • business model"), 9.2, color="D7E3EF")
    p = b.paragraphs[0]
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    shape = p.add_run().add_picture(str(PHOTO), width=Inches(2.25))
    alt(shape, "AURA prototype glove", "Current AURA glove worn on a hand, with five finger sensors and the AMOLED electronics module.")
    p = b.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    set_font(p.add_run("THE PITCH IN ONE LINE"), 8.5, True, ORANGE)
    p = b.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    set_font(p.add_run("The wearer signs; AURA speaks. The other person speaks; AURA shows the response."), 11.3, True, NAVY)
    p = b.add_paragraph()
    p.alignment = WD_ALIGN_PARAGRAPH.CENTER
    set_font(p.add_run("Prepared 22 August 2026"), 8.5, color=MUTED)
    doc.add_paragraph()
    callout(doc, "Responsible claim boundary", "AURA is a configurable one-hand gesture communication interface. The current prototype is not a universal ASL/VSL translator and does not replace a qualified interpreter in high-stakes settings.", "warn")


def pil_font(size, bold=False):
    return ImageFont.truetype(r"C:\Windows\Fonts\arialbd.ttf" if bold else r"C:\Windows\Fonts\arial.ttf", size)


def wrap(draw, text, width, f):
    lines, current = [], ""
    for word in text.split():
        candidate = word if not current else current + " " + word
        if draw.textbbox((0, 0), candidate, font=f)[2] <= width:
            current = candidate
        else:
            if current:
                lines.append(current)
            current = word
    if current:
        lines.append(current)
    return lines


def centered(draw, rect, text, f, fill):
    x1, y1, x2, y2 = rect
    lines = wrap(draw, text, x2 - x1 - 20, f)
    y = y1 + (y2 - y1 - len(lines) * (f.size + 6)) / 2
    for line in lines:
        box = draw.textbbox((0, 0), line, font=f)
        x = x1 + (x2 - x1 - (box[2] - box[0])) / 2
        draw.text((x, y), line, font=f, fill=fill)
        y += f.size + 6


def arrow(draw, a, b, color):
    draw.line([a, b], fill=color, width=7)
    ang = math.atan2(b[1] - a[1], b[0] - a[0])
    pts = [b]
    for offset in (-math.pi / 6, math.pi / 6):
        pts.append((b[0] - 17 * math.cos(ang + offset), b[1] - 17 * math.sin(ang + offset)))
    draw.polygon(pts, fill=color)


def make_visuals():
    im = Image.new("RGB", (1700, 930), "white")
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((30, 30, 1670, 900), 25, fill="#FBFCFD", outline="#C9D2DC", width=3)
    d.rectangle((30, 30, 1670, 135), fill="#0B1F33")
    d.text((75, 60), "AURA BIDIRECTIONAL EDGE–CLOUD ARCHITECTURE", font=pil_font(34, True), fill="white")
    d.text((75, 103), "Core gesture expression is local; cloud augments return speech and optional AI.", font=pil_font(20), fill="#D7E3EF")
    d.rounded_rectangle((65, 180, 250, 500), 18, fill="#E8F5F2", outline="#118A7E", width=3)
    d.text((101, 212), "I SIGN", font=pil_font(30, True), fill="#118A7E")
    d.multiline_text((101, 270), "Signer →\npartner\n\nEDGE\nOFFLINE", font=pil_font(23, True), fill="#1F2937", spacing=8)
    top = [
        (290, 220, 510, 360, "5 flex sensors + QMI8658 IMU"),
        (590, 220, 825, 360, "ESP32-S3 TinyML inference"),
        (905, 220, 1135, 360, "Stabilization + 1 s endpoint"),
        (1215, 220, 1605, 360, "AMOLED text + local speech"),
    ]
    for i, box in enumerate(top):
        d.rounded_rectangle(box[:4], 18, fill="#EAF2F8" if i < 3 else "#E8F5F2", outline="#163A5F" if i < 3 else "#118A7E", width=3)
        centered(d, box[:4], box[4], pil_font(22, True), "#1F2937")
        if i:
            arrow(d, (top[i-1][2] + 10, 290), (box[0] - 10, 290), "#118A7E")
    d.text((290, 405), "No raw gesture stream leaves the wearable.", font=pil_font(21, True), fill="#2E7D32")
    d.rounded_rectangle((65, 545, 250, 865), 18, fill="#FFF3E4", outline="#F28C28", width=3)
    d.text((83, 580), "LISTEN", font=pil_font(30, True), fill="#C96700")
    d.multiline_text((93, 638), "Partner →\nsigner\n\nCLOUD\nASSISTED", font=pil_font(23, True), fill="#1F2937", spacing=8)
    bottom = [
        (290, 590, 500, 730, "ES8311 mic 16 kHz PCM"),
        (565, 590, 790, 730, "TLS + HMAC request"),
        (855, 590, 1080, 730, "FastAPI backend"),
        (1145, 590, 1370, 730, "Gemini interpretation"),
        (1435, 590, 1610, 730, "Text + tokens"),
    ]
    for i, box in enumerate(bottom):
        d.rounded_rectangle(box[:4], 18, fill="#FFF3E4" if i < 2 else "#EAF2F8", outline="#C96700" if i < 2 else "#163A5F", width=3)
        centered(d, box[:4], box[4], pil_font(21, True), "#1F2937")
        if i:
            arrow(d, (bottom[i-1][2] + 8, 660), (box[0] - 8, 660), "#F28C28")
    d.rounded_rectangle((680, 785, 1490, 850), 16, fill="#E8F5F2", outline="#118A7E", width=3)
    centered(d, (680, 785, 1490, 850), "AMOLED transcript + local/SD animation + text fallback", pil_font(20, True), "#1F2937")
    arrow(d, (1520, 740), (1460, 785), "#118A7E")
    im.save(ARCH)

    im = Image.new("RGB", (1500, 720), "white")
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((20, 20, 1480, 700), 24, fill="#FBFCFD", outline="#C9D2DC", width=3)
    d.text((60, 48), "ILLUSTRATIVE THREE-YEAR OPERATING PATH", font=pil_font(33, True), fill="#0B1F33")
    d.text((60, 94), "Revenue and EBITDA in VND billion • hypothesis, not guarantee", font=pil_font(21), fill="#5E6B78")
    rev, ebitda, years = [0.815, 4.420, 13.750], [-1.024, -0.500, 2.380], ["Year 1", "Year 2", "Year 3"]
    left, top, right, bottom = 105, 165, 1430, 610
    zero = bottom - 2 / 16 * (bottom - top)
    for v in range(-2, 15, 2):
        y = bottom - (v + 2) / 16 * (bottom - top)
        d.line((left, y, right, y), fill="#E0E5EA", width=1)
        d.text((44, y - 11), str(v), font=pil_font(17), fill="#5E6B78")
    d.line((left, zero, right, zero), fill="#7B8794", width=3)
    for i, year in enumerate(years):
        cx = 280 + i * 390
        for j, value in enumerate((rev[i], ebitda[i])):
            x1 = cx + j * 125 - 70
            x2 = x1 + 90
            y = bottom - (value + 2) / 16 * (bottom - top)
            color = "#118A7E" if j == 0 else ("#F28C28" if value >= 0 else "#B3261E")
            d.rounded_rectangle((x1, min(y, zero), x2, max(y, zero)), 7, fill=color)
            d.text((x1 - 3, y - 28 if value >= 0 else y + 6), f"{value:.2f}", font=pil_font(17, True), fill="#1F2937")
        d.text((cx - 55, 635), year, font=pil_font(21, True), fill="#0B1F33")
    d.rounded_rectangle((1070, 62, 1110, 95), 5, fill="#118A7E")
    d.text((1120, 64), "Revenue", font=pil_font(18, True), fill="#1F2937")
    d.rounded_rectangle((1255, 62, 1295, 95), 5, fill="#F28C28")
    d.text((1305, 64), "EBITDA", font=pil_font(18, True), fill="#1F2937")
    im.save(FINANCE)

    im = Image.new("RGB", (1500, 560), "white")
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((20, 20, 1480, 540), 24, fill="#FBFCFD", outline="#C9D2DC", width=3)
    d.text((60, 50), "EVIDENCE-GATED ROUTE TO MARKET", font=pil_font(33, True), fill="#0B1F33")
    stages = [
        ("01", "DISCOVERY", "30 users + 20 stakeholders", "Need • comfort • jobs", "#EAF2F8", "#163A5F"),
        ("02", "USABILITY", "20 devices / 2 sites", "Tasks • fit • errors", "#E8F5F2", "#118A7E"),
        ("03", "PAID PILOT", "100–150 units / 8–12 sites", "Price • support • RFQs", "#FFF3E4", "#C96700"),
        ("04", "REGIONAL", "Evidence-backed launch", "Repeat orders • reliability", "#F4F6F9", "#0B1F33"),
    ]
    for i, (num, name, scale, evidence, fill, outline) in enumerate(stages):
        x1 = 55 + i * 360
        box = (x1, 145, x1 + 300, 465)
        d.rounded_rectangle(box, 20, fill=fill, outline=outline, width=4)
        d.text((x1 + 25, 170), num, font=pil_font(28, True), fill=outline)
        d.text((x1 + 25, 225), name, font=pil_font(25, True), fill="#0B1F33")
        for n, line in enumerate(wrap(d, scale, 250, pil_font(21, True))):
            d.text((x1 + 25, 278 + n * 30), line, font=pil_font(21, True), fill="#1F2937")
        d.text((x1 + 25, 382), evidence, font=pil_font(17), fill="#5E6B78")
        if i < 3:
            arrow(d, (x1 + 310, 305), (x1 + 350, 305), "#F28C28")
    im.save(PILOT)


def add_inline(p, text, size=10.2):
    """Render a small subset of Markdown emphasis and links."""
    pattern = re.compile(r"(\*\*.*?\*\*|\[.*?\]\(https?://.*?\))")
    pos = 0
    for m in pattern.finditer(text):
        if m.start() > pos:
            set_font(p.add_run(text[pos:m.start()]), size)
        token = m.group(0)
        if token.startswith("**"):
            set_font(p.add_run(token[2:-2]), size, True)
        else:
            lm = re.match(r"\[(.*?)\]\((.*?)\)", token)
            hyperlink(p, lm.group(1), lm.group(2))
        pos = m.end()
    if pos < len(text):
        set_font(p.add_run(text[pos:]), size)


def add_section_page_start(doc):
    """Start a major section on a new page without creating a trailing blank page."""
    p = doc.add_paragraph()
    p.paragraph_format.page_break_before = True
    p.paragraph_format.keep_with_next = True
    p.paragraph_format.space_before = Pt(0)
    p.paragraph_format.space_after = Pt(0)
    p.paragraph_format.line_spacing = Pt(1)
    set_font(p.add_run("\u200b"), 1, color=WHITE)


def new_numbering_id(doc):
    """Create a fresh level-0 decimal numbering instance that restarts at 1."""
    numbering = doc.part.numbering_part.element
    style_num_id = doc.styles["List Number"]._element.pPr.numPr.numId.val
    base_num = next(
        node for node in numbering.findall(qn("w:num"))
        if int(node.get(qn("w:numId"))) == int(style_num_id)
    )
    abstract_id = base_num.find(qn("w:abstractNumId")).get(qn("w:val"))
    existing = [int(node.get(qn("w:numId"))) for node in numbering.findall(qn("w:num"))]
    num_id = max(existing, default=0) + 1

    num = OxmlElement("w:num")
    num.set(qn("w:numId"), str(num_id))
    abstract = OxmlElement("w:abstractNumId")
    abstract.set(qn("w:val"), str(abstract_id))
    num.append(abstract)
    override = OxmlElement("w:lvlOverride")
    override.set(qn("w:ilvl"), "0")
    start = OxmlElement("w:startOverride")
    start.set(qn("w:val"), "1")
    override.append(start)
    num.append(override)
    numbering.append(num)
    return num_id


def assign_numbering(paragraph, num_id):
    ppr = paragraph._p.get_or_add_pPr()
    numpr = ppr.find(qn("w:numPr"))
    if numpr is None:
        numpr = OxmlElement("w:numPr")
        ppr.append(numpr)
    ilvl = numpr.find(qn("w:ilvl"))
    if ilvl is None:
        ilvl = OxmlElement("w:ilvl")
        numpr.append(ilvl)
    ilvl.set(qn("w:val"), "0")
    numid = numpr.find(qn("w:numId"))
    if numid is None:
        numid = OxmlElement("w:numId")
        numpr.append(numid)
    numid.set(qn("w:val"), str(num_id))


def render_content(doc):
    lines = CONTENT.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines):
        raw = lines[i].rstrip()
        if not raw:
            i += 1
            continue
        if raw.startswith("# "):
            m = re.match(r"#\s+([0-9A-Z]+)\s*[—-]\s*(.*)", raw)
            section_id = m.group(1) if m else ""
            section_banner(doc, section_id, m.group(2) if m else raw[2:])
            i += 1
            continue
        if raw.startswith("## "):
            doc.add_heading(raw[3:].strip(), level=2)
            i += 1
            continue
        if raw.startswith("### "):
            doc.add_heading(raw[4:].strip(), level=3)
            i += 1
            continue
        if raw.startswith("> [!"):
            m = re.match(r"> \[!(NOTE|WARNING|RISK|DARK)\] (.*)", raw)
            title = m.group(2) if m else "Note"
            kind = {"NOTE": "note", "WARNING": "warn", "RISK": "risk", "DARK": "dark"}.get(m.group(1) if m else "NOTE", "note")
            i += 1
            body = []
            while i < len(lines) and lines[i].startswith(">"):
                body.append(lines[i][1:].strip())
                i += 1
            callout(doc, title, " ".join(body), kind)
            continue
        if raw.startswith("[[FIG:"):
            add_figure(doc, raw[6:-2])
            i += 1
            continue
        if raw.startswith("|"):
            block = []
            while i < len(lines) and lines[i].startswith("|"):
                block.append(lines[i])
                i += 1
            cells = [[c.strip() for c in row.strip("|").split("|")] for row in block]
            if len(cells) >= 2 and all(re.fullmatch(r":?-+:?", c.replace(" ", "")) for c in cells[1]):
                table(doc, cells[0], cells[2:])
            continue
        if raw.startswith("- "):
            while i < len(lines) and lines[i].startswith("- "):
                p = doc.add_paragraph(style="List Bullet")
                p.paragraph_format.space_after = Pt(3)
                add_inline(p, lines[i][2:].strip(), 10.2)
                i += 1
            continue
        if re.match(r"\d+\. ", raw):
            num_id = new_numbering_id(doc)
            while i < len(lines) and re.match(r"\d+\. ", lines[i]):
                p = doc.add_paragraph(style="List Number")
                p.paragraph_format.space_after = Pt(3)
                assign_numbering(p, num_id)
                add_inline(p, re.sub(r"^\d+\.\s+", "", lines[i]), 9.9)
                i += 1
            continue
        paragraph = [raw]
        i += 1
        while i < len(lines) and lines[i].strip() and not re.match(r"(#|>|\||- |\d+\. |\[\[FIG:)", lines[i]):
            paragraph.append(lines[i].strip())
            i += 1
        p = doc.add_paragraph()
        p.paragraph_format.space_after = Pt(5)
        p.paragraph_format.line_spacing = 1.18
        add_inline(p, " ".join(paragraph))


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    WORK.mkdir(parents=True, exist_ok=True)
    make_visuals()
    doc = Document()
    configure(doc)
    doc.core_properties.title = "BKI 2026 Grand Final — A.U.R.A. Startup Report"
    doc.core_properties.subject = "Standalone bidirectional wearable communication assistant"
    doc.core_properties.author = "A.U.R.A. Team"
    doc.core_properties.keywords = "AURA, accessibility, ESP32-S3, TinyML, BKI 2026"
    add_photo_cover(doc)
    doc.add_page_break()
    render_content(doc)
    doc.save(DOCX)
    print(f"Created {DOCX}")


if __name__ == "__main__":
    build()
