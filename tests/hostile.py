"""Writes small files that ask for a lot of time or memory. Each has to open or be refused
soon, within the memory that run.py allows.

    hostile.py <folder>
"""

import gzip
import pathlib
import sys
import zipfile

OFFICE = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
PACKAGE = "http://schemas.openxmlformats.org/package/2006/relationships"
SHEET = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
OASIS = {
    "office": "office",
    "table": "table",
    "text": "text",
    "style": "style",
    "number": "datastyle",
}


def workbook(sheets: str, names: str = "") -> str:
    return (
        '<gnm:Workbook xmlns:gnm="http://www.gnumeric.org/v10.dtd">'
        f"{names}<gnm:Sheets>{sheets}</gnm:Sheets></gnm:Workbook>"
    )


def sheet(content: str, name: str = "S") -> str:
    return f"<gnm:Sheet><gnm:Name>{name}</gnm:Name>{content}</gnm:Sheet>"


def cell(row: int, text: str, column: int = 0, more: str = "") -> str:
    return f'<gnm:Cell Row="{row}" Col="{column}"{more}>{text}</gnm:Cell>'


def cells(*items: str) -> str:
    return workbook(sheet(f"<gnm:Cells>{''.join(items)}</gnm:Cells>"))


def styles(count: int) -> str:
    regions = "".join(
        f'<gnm:StyleRegion startCol="{i % 200}" endCol="{i % 200}" startRow="{i // 200}"'
        f' endRow="{i // 200}"><gnm:Style Fore="{i:x}:0:0" Format="0"/></gnm:StyleRegion>'
        for i in range(count)
    )
    return workbook(sheet(f"<gnm:Styles>{regions}</gnm:Styles>"))


ENTITIES = (
    '<!DOCTYPE a [<!ENTITY a "aaaaaaaaaa"><!ENTITY b "&a;&a;&a;&a;&a;&a;&a;&a;">'
    '<!ENTITY c "&b;&b;&b;&b;&b;&b;&b;&b;">]>'
)
OUTSIDE = '<!DOCTYPE a [<!ENTITY a SYSTEM "file:///etc/hostname">]>'

GNUMERIC = {
    "nested": "<a>" * 1000000,
    "nested-cells": cells('<gnm:Cell Row="0" Col="0">' * 200000),
    "entities": ENTITIES + workbook(sheet("", "&c;")),
    "outside": OUTSIDE + workbook(sheet("", "&a;")),
    "zeros": "\0" * 50000000,
    "parentheses": cells(cell(0, "=" + "(" * 200000 + "1" + ")" * 200000)),
    "signs": cells(cell(0, "=" + "-" * 500000 + "1")),
    "sums": cells(cell(0, "=" + "1+" * 500000 + "1")),
    "calls": cells(cell(0, "=" + "ABS(" * 100000 + "1" + ")" * 100000)),
    "powers": cells(cell(0, "=" + "2^" * 300000 + "1")),
    "powers-short": cells(cell(0, "=" + "2^" * 30000 + "1")),
    "array": cells(cell(0, "=A1", 0, ' Rows="1048576" Cols="16384"')),
    "arrays": cells(
        *(cell(i, "=ROW(A1:A60000)*COLUMN(A1:IV1)") for i in range(100))
    ),
    "whole-sheet": cells(
        cell(60000, "1", 600),
        *(cell(i, "=SUM($B:$XFD)+COUNTIF($B:$XFD,1)") for i in range(1000)),
    ),
    "chain": cells(cell(0, "1"), *(cell(i, f"=A{i}+1") for i in range(1, 60000))),
    "circle": cells(*(cell(i, f"=A{(i + 1) % 20000 + 1}+1") for i in range(20000))),
    "doubling": cells(
        cell(0, "aaaaaaaa"), *(cell(i, f"=A{i}&amp;A{i}") for i in range(1, 60))
    ),
    "repeated-text": cells(*(cell(i, '=REPT("x",1000000000)') for i in range(20))),
    "long-results": cells(*(cell(i, '=REPT("x",1000000)&amp;ROW()') for i in range(300))),
    "long-array": cells(
        cell(0, '=SUM(LEN(REPT("x",1000000)&amp;ROW(A1:A100000)))', 0, ' Rows="1" Cols="1"')
    ),
    "sheets": workbook("".join(sheet("", f"S{i}") for i in range(100000))),
    "names-in-circles": workbook(
        sheet(f"<gnm:Cells>{cell(0, '=n0')}</gnm:Cells>"),
        "<gnm:Names>"
        + "".join(
            f"<gnm:Name><gnm:name>n{i}</gnm:name><gnm:value>n{(i + 1) % 2000}+"
            f"n{(i + 2) % 2000}</gnm:value><gnm:position>A1</gnm:position></gnm:Name>"
            for i in range(2000)
        )
        + "</gnm:Names>",
    ),
    "styles": styles(100000),
    "sizes": workbook(
        sheet(
            "<gnm:Cols>"
            + '<gnm:ColInfo No="0" Unit="1e300" Count="999999999"/>' * 1000
            + "</gnm:Cols>"
        )
    ),
}


def ods(row: str, looks: str = "", rows: str = "") -> dict[str, str]:
    spaces = " ".join(
        f'xmlns:{name}="urn:oasis:names:tc:opendocument:xmlns:{space}:1.0"'
        for name, space in OASIS.items()
    )
    return {
        "mimetype": "application/vnd.oasis.opendocument.spreadsheet",
        "content.xml": f"<office:document-content {spaces}><office:automatic-styles>"
        f"{looks}</office:automatic-styles><office:body><office:spreadsheet>"
        f'<table:table table:name="S"><table:table-row{rows}>{row}</table:table-row>'
        "</table:table></office:spreadsheet></office:body></office:document-content>",
    }


def value(more: str) -> str:
    return (
        f'<table:table-cell office:value-type="float" office:value="1"{more}>'
        "<text:p>1</text:p></table:table-cell>"
    )


ALL_ROWS = ' table:number-rows-repeated="1048576"'
SPACES = (
    '<table:table-cell office:value-type="string"><text:p><text:s text:c="2000000000"/>'
    "</text:p></table:table-cell>"
)
ODS = {
    "repeated": ods(value(' table:number-columns-repeated="16384"'), "", ALL_ROWS),
    "repeated-rows": ods(value(""), "", ' table:number-rows-repeated="200000"'),
    "repeated-formulas": ods(
        value(' table:formula="of:=[.A1]" table:number-columns-repeated="500"'),
        "",
        ALL_ROWS,
    ),
    "spaces": ods(SPACES * 50),
    "matrix": ods(
        value(
            ' table:formula="of:=[.A1]" table:number-matrix-columns-spanned="16384"'
            ' table:number-matrix-rows-spanned="1048576"'
        )
    ),
    "spans": ods(
        value(' table:number-columns-spanned="16384" table:number-rows-spanned="9999999"')
        * 3000
    ),
    "digits": ods(
        value(' table:style-name="c"'),
        '<number:number-style style:name="N"><number:number number:decimal-places="'
        '2000000000" number:min-integer-digits="2000000000"/></number:number-style>'
        '<style:style style:name="c" style:family="table-cell" style:data-style-name="N"/>',
    ),
    "parents-in-circles": ods(
        value(' table:style-name="a"'),
        '<style:style style:name="a" style:family="table-cell" style:parent-style-name="b"/>'
        '<style:style style:name="b" style:family="table-cell" style:parent-style-name="a"/>',
    ),
}


def xlsx(content: str, strings: str = "") -> dict[str, str]:
    spaces = f'xmlns="{SHEET}" xmlns:r="{OFFICE}"'
    return {
        "_rels/.rels": f'<Relationships xmlns="{PACKAGE}"><Relationship Id="r1" '
        f'Type="{OFFICE}/officeDocument" Target="xl/workbook.xml"/></Relationships>',
        "xl/workbook.xml": f'<workbook {spaces}><sheets><sheet name="S" sheetId="1" '
        'r:id="r1"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": f'<Relationships xmlns="{PACKAGE}">'
        f'<Relationship Id="r1" Type="{OFFICE}/worksheet" Target="sheet1.xml"/>'
        f'<Relationship Id="r2" Type="{OFFICE}/sharedStrings" Target="strings.xml"/>'
        "</Relationships>",
        "xl/sheet1.xml": f"<worksheet {spaces}>{content}</worksheet>",
        "xl/strings.xml": f"<sst {spaces}>{strings}</sst>",
    }


def rule(areas: str) -> str:
    return (
        f'<conditionalFormatting sqref="{areas}"><cfRule type="expression" priority="1">'
        "<formula>A1&gt;1</formula></cfRule></conditionalFormatting>"
    )


XLSX = {
    "texts": xlsx(
        "<sheetData>"
        + "".join(
            f'<row r="{i}"><c r="A{i}" t="s"><v>0</v></c></row>' for i in range(1, 50001)
        )
        + "</sheetData>",
        "<si><t>" + "x" * 5000000 + "</t></si>",
    ),
    "shared-formula": xlsx(
        '<sheetData><row r="1"><c r="A1"><f t="shared" ref="A1:XFD1048576" si="0">'
        "SUM(B1:XFD60000)</f></c></row>"
        + "".join(
            f'<row r="{i}"><c r="A{i}"><f t="shared" si="0"/></c></row>'
            for i in range(2, 10000)
        )
        + "</sheetData>"
    ),
    "rules": xlsx("".join(rule(f"A1:A{i}") for i in range(1, 5000))),
    "rule-with-areas": xlsx(rule(" ".join(f"A{i * 2 + 1}" for i in range(50000)))),
    "columns": xlsx("<cols>" + '<col min="1" max="16384" width="1e300"/>' * 30000 + "</cols>"),
    "links": xlsx(
        "<hyperlinks>"
        + "".join(f'<hyperlink ref="A1:XFD1048576" location="S!A{i}"/>' for i in range(9000))
        + "</hyperlinks>"
    ),
}


def write(folder: pathlib.Path) -> list[pathlib.Path]:
    folder.mkdir(parents=True, exist_ok=True)
    written = []
    for name, text in GNUMERIC.items():
        written.append(folder / f"{name}.gnumeric")
        written[-1].write_bytes(gzip.compress(text.encode(), 6, mtime=0))
    for ending, files in (("ods", ODS), ("xlsx", XLSX)):
        for name, parts in files.items():
            written.append(folder / f"{name}.{ending}")
            with zipfile.ZipFile(written[-1], "w", zipfile.ZIP_DEFLATED) as archive:
                for part, text in parts.items():
                    archive.writestr(part, text)
    return written


if __name__ == "__main__":
    write(pathlib.Path(sys.argv[1]))
