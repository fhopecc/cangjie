"""Convert Cangjie5_TC.txt to the UTF-8 TSV consumed by CangjieTSF.dll.
Usage: py prepare_dictionary.py Cangjie5_TC.txt [BIAU1.TXT]
"""
import csv
import sys
from pathlib import Path


def prepare(source: Path, frequency: Path | None = None, dest: Path = Path('cangjie.tsv')):
    ranks = {}
    if frequency and frequency.exists():
        # BIAU1.TXT from zhongwen.文: CSV with columns 字,字頻序號.
        with frequency.open('r', encoding='utf-8-sig', newline='') as f:
            for row in csv.DictReader(f):
                try:
                    if len(row['字']) == 1:
                        ranks[row['字']] = int(row['字頻序號'])
                except (KeyError, ValueError, TypeError):
                    continue
    seen = set()
    count = 0
    with source.open('r', encoding='utf-8-sig') as inp, dest.open('w', encoding='utf-8', newline='') as out:
        for line in inp:
            if line.startswith('#') or line.startswith('%'):
                continue
            parts = line.rstrip('\r\n').split('\t')
            if len(parts) < 2:
                continue
            char, code = parts[0].strip(), parts[1].strip().lower()
            if not char or not (1 <= len(code) <= 5) or not all('a' <= c <= 'y' for c in code):
                continue
            if (code, char) in seen:
                continue
            seen.add((code, char))
            out.write(f'{code}\t{char}\t{ranks.get(char, 5732)}\n')
            count += 1
    if not count:
        dest.unlink(missing_ok=True)
        raise ValueError('沒有有效碼表項目，請確認 Cangjie5_TC.txt 格式')
    print(f'已產生 {dest}，{count} 筆')


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        raise SystemExit('用法：py prepare_dictionary.py Cangjie5_TC.txt [BIAU1.TXT]')
    prepare(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv) == 3 else None)
