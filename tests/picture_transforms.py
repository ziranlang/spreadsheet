"""Render saved drawings independently using CairoSVG and a four-color oracle."""
import base64
import gzip
import io
import pathlib
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

import cairosvg
from PIL import Image

import run
from xlsx_drawings import anchor, document


def picture(attrs, crop=''):
    return (f'<pic><blipFill><a:blip r:embed="r1"/>{crop}<a:stretch><a:fillRect/>'
            f'</a:stretch></blipFill><spPr><a:xfrm {attrs}/><a:prstGeom prst="rect"/></spPr></pic>')


def check(tool, path):
    colors = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)]
    source = Image.new('RGB', (80, 40))
    for i, color in enumerate(colors):
        x, y = i % 2 * 40, i // 2 * 20
        source.paste(color, (x, y, x + 40, y + 20))
    media = io.BytesIO()
    source.save(media, 'PNG')
    saved = path.with_suffix('.gnumeric')
    ods = path.with_suffix('.ods')
    cases = [('flipH="true"', '1032'), ('flipV="1"', '2301'), ('rot="-10800000"', '3210'),
             ('rot="5400000"', '2031'), ('rot="-5400000"', '1302'),
             ('rot="27000000" flipH="1"', '3120'), ('rot="1800000"', None)]
    for attrs, expected in cases:
        document(path, anchor(60, 60, 80, 40, picture(attrs)), media=media.getvalue())
        assert not subprocess.check_output([tool, path, '--omissions'])
        subprocess.check_output([tool, path, saved])
        subprocess.check_output([tool, saved, ods, 'ods'])
        if attrs == 'rot="5400000"':
            pdf = path.with_suffix(".pdf")
            subprocess.run(["ssconvert", saved, pdf], check=True)
            data = subprocess.check_output(["pdftoppm", "-singlefile", "-scale-to", "900", "-png", pdf])
            page = Image.open(io.BytesIO(data)).convert("RGB")
            # GOffice can read the data but print nothing without intrinsic dimensions.
            pixels = page.get_flattened_data() if hasattr(page, "get_flattened_data") else list(page.getdata())
            corners = [pixels.index(colors[int(i)]) for i in expected]
            assert corners == sorted(corners)
            assert all(pixels.count(color) > 400 for color in colors)
        raw = saved.read_bytes()
        root = ET.fromstring(gzip.decompress(raw) if raw.startswith(b'\x1f\x8b') else raw)
        svg = base64.b64decode(root.find('.//{*}GOImage').text)
        with zipfile.ZipFile(ods) as archive:
            assert archive.read('Pictures/1.svg') == svg
        image = Image.open(io.BytesIO(cairosvg.svg2png(bytestring=svg))).convert('RGBA')
        w, h = image.size
        if expected:
            assert (w, h) == ((40, 80) if '5400000' in attrs or '27000000' in attrs else (80, 40))
            samples = [(x, y) for y in (h//4, 3*h//4) for x in (w//4, 3*w//4)]
        else:
            assert abs(w - 89.28) < 1 and abs(h - 74.64) < 1
            assert image.getpixel((1, 1))[3] == 0
            samples = [(32, 19), (67, 39), (22, 36), (57, 56)]
            expected = '0123'
        assert [image.getpixel(p) for p in samples] == [colors[int(i)] + (255,) for i in expected], attrs

    # Crop the left half before mirroring. A second placement shares the source.
    body = anchor(60, 60, 80, 40, picture('flipH="1"', '<a:srcRect l="50000"/>'))
    body += anchor(60, 160, 80, 40, picture('flipV="1"'))
    document(path, body, media=media.getvalue())
    subprocess.check_output([tool, path, ods, 'ods'])
    with zipfile.ZipFile(ods) as archive:
        for index, order in enumerate(('1133', '2301'), 1):
            svg = archive.read(f'Pictures/{index}.svg')
            bitmap = Image.open(io.BytesIO(cairosvg.svg2png(bytestring=svg))).convert('RGB')
            assert [bitmap.getpixel((x, y)) for y in (10, 30) for x in (20, 60)] == [
                colors[int(i)] for i in order]

    # A reflected parent reverses the sense of its child's rotation.
    group = ('<grpSp><grpSpPr><a:xfrm flipH="1"><a:off x="0" y="0"/>'
             '<a:ext cx="120" cy="120"/><a:chOff x="0" y="0"/>'
             '<a:chExt cx="120" cy="120"/></a:xfrm></grpSpPr>')
    child = picture('rot="5400000"').replace('5400000"/>', '5400000"><a:off x="20" y="40"/>'
                                            '<a:ext cx="80" cy="40"/></a:xfrm>')
    jpeg = io.BytesIO()
    source.save(jpeg, 'JPEG', quality=95)
    document(path, anchor(60, 60, 120, 120, group + child + '</grpSp>'), media=jpeg.getvalue())
    assert not subprocess.check_output([tool, path, '--omissions'])
    subprocess.check_output([tool, path, ods, 'ods'])
    with zipfile.ZipFile(ods) as archive:
        svg = archive.read('Pictures/1.svg')
        bitmap = Image.open(io.BytesIO(cairosvg.svg2png(bytestring=svg))).convert('RGB')
        for point, index in zip([(10, 20), (30, 20), (10, 60), (30, 60)], [0, 2, 1, 3]):
            assert max(abs(a-b) for a, b in zip(bitmap.getpixel(point), colors[index])) < 12

    for data, crop in [(b'<svg/>', ''), (media.getvalue(), '<a:srcRect l="100000"/>')]:
        document(path, anchor(60, 60, 80, 40, picture('flipH="1"', crop)), media=data)
        assert subprocess.check_output([tool, path, '--omissions']) == b'pictureTransform\n'


if __name__ == '__main__':
    tool, = run.build([run.HERE / 'files.c'])
    with tempfile.TemporaryDirectory() as folder:
        check(tool, pathlib.Path(folder) / 'pictures.xlsx')
    print('XLSX picture transforms, Gnumeric and ODS render checks passed')
