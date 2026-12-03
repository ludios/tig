"""Compares the per-line colors of two tokenizer runs over LIST.
Usage: python3 -I compare.py LIST OUT_A OUT_B [--examples N]"""
import json
import sys
from collections import defaultdict

list_path, out_a, out_b = sys.argv[1:4]
max_examples = int(sys.argv[5]) if len(sys.argv) > 5 else 3
WS = {0x20, 0x09}


def expand(pieces, units):
    """Per-UTF-16-unit (color, font) for a line of `units` code units."""
    styles = [None] * units
    for i, (start, color, font) in enumerate(pieces):
        end = pieces[i + 1][0] if i + 1 < len(pieces) else units
        for k in range(start, end):
            styles[k] = (color, font)
    return styles


def summary(path):
    rows = {}
    for row in open(path + "/summary.tsv", encoding="utf-8"):
        lang, file, lines, ms, flagged = row.rstrip("\n").split("\t")
        rows[file] = (int(lines), float(ms), int(flagged))
    return rows


sum_a, sum_b = summary(out_a), summary(out_b)
stats = defaultdict(lambda: defaultdict(float))
examples = defaultdict(list)
for row in open(list_path, encoding="utf-8"):
    lang, path, name = row.rstrip("\n").split("\t")
    if path not in sum_a or path not in sum_b:
        stats[lang]["missing"] += 1
        continue
    a = open(f"{out_a}/{name}.jsonl", encoding="utf-8").read().split("\n")[:-1]
    b = open(f"{out_b}/{name}.jsonl", encoding="utf-8").read().split("\n")[:-1]
    s = stats[lang]
    s["files"] += 1
    s["ms_a"] += sum_a[path][1]
    s["ms_b"] += sum_b[path][1]
    s["flag_a"] += sum_a[path][2]
    s["flag_b"] += sum_b[path][2]
    assert len(a) == len(b), (path, len(a), len(b))
    s["lines"] += len(a)
    if a == b:
        continue
    text = open(path, encoding="utf-8", newline="").read().lstrip("﻿").split("\n")
    file_bad = False
    tainted = False
    for n, (la, lb) in enumerate(zip(a, b)):
        if la == lb:
            continue
        pa, pb = json.loads(la), json.loads(lb)
        if pa == "timeout" or pb == "timeout":
            # After a time limit hit, the two states legitimately differ.
            tainted = True
            s["timeout_lines"] += 1
            continue
        if tainted:
            s["after_timeout_lines"] += 1
            continue
        s["strict_lines"] += 1
        units = text[n].rstrip("\r").encode("utf-16-le")
        count = len(units) // 2
        ea, eb = expand(pa or [], count), expand(pb or [], count)
        bad = 0
        for k in range(count):
            unit = units[2 * k] | (units[2 * k + 1] << 8)
            if unit in WS:
                continue
            if ea[k] != eb[k]:
                bad += 1
        if bad:
            s["visible_lines"] += 1
            s["visible_chars"] += bad
            file_bad = True
            if len(examples[lang]) < max_examples:
                examples[lang].append((path, n + 1, text[n][:160], la[:300], lb[:300]))
    if file_bad:
        s["bad_files"] += 1

total = defaultdict(float)
print(f"{'lang':22} {'files':>5} {'lines':>7} {'strict':>7} {'visible':>7} {'chars':>7} {'badfiles':>8} {'ms_a':>8} {'ms_b':>8} {'a/b':>5} {'tmo':>4} {'flagB':>5}")
for lang in sorted(stats):
    s = stats[lang]
    for k, v in s.items():
        total[k] += v
    ratio = s["ms_a"] / s["ms_b"] if s["ms_b"] else 0
    print(f"{lang:22} {int(s['files']):5} {int(s['lines']):7} {int(s['strict_lines']):7} {int(s['visible_lines']):7} {int(s['visible_chars']):7} {int(s['bad_files']):8} {s['ms_a']:8.0f} {s['ms_b']:8.0f} {ratio:5.1f} {int(s['timeout_lines']):4} {int(s['flag_b']):5}")
s = total
print(f"{'TOTAL':22} {int(s['files']):5} {int(s['lines']):7} {int(s['strict_lines']):7} {int(s['visible_lines']):7} {int(s['visible_chars']):7} {int(s['bad_files']):8} {s['ms_a']:8.0f} {s['ms_b']:8.0f} {s['ms_a'] / s['ms_b']:5.1f} {int(s['timeout_lines']):4} {int(s['flag_b']):5}")
print(f"after-timeout lines skipped: {int(s['after_timeout_lines'])}; missing files: {int(s['missing'])}")
for lang in sorted(examples):
    for path, n, line, la, lb in examples[lang]:
        print(f"\n[{lang}] {path}:{n}\n  text: {line!r}\n  A: {la}\n  B: {lb}")
