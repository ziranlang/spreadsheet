"""Median CPU microseconds per checked ODF paragraph, excluding warm-up."""
import pathlib
import statistics
import subprocess
import tempfile

with tempfile.TemporaryDirectory() as folder:
    exe = pathlib.Path(folder) / 'paragraph'
    subprocess.run(['cc', '-std=c99', '-O2', '-ffunction-sections', '-fdata-sections',
                    '-Wl,--gc-sections', 'tests/benchmarks/paragraph.c', 'ods.c', 'xml.c',
                    'ods_looks.c', 'gnumeric.c', 'looks.c', 'cells.c', '../formula/value.c',
                    '-lm', '-o', exe], check=True)
    times = {}
    for line in subprocess.check_output([exe], text=True).splitlines():
        spaces, us = line.split()
        times.setdefault(spaces, []).append(float(us))
    for spaces, samples in times.items():
        print(spaces, statistics.median(samples[1:]))
