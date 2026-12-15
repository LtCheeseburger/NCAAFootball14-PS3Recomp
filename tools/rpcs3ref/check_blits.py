"""Check a directory of per-frame verify_blits.py reports from the exhibition route."""
import argparse
import json
from pathlib import Path


def check(root, start=100, count=15):
    results = []
    for frame in range(start, start + count):
        path = root / str(frame) / 'copies.json'
        # Ignore display copies and unrelated pairs. An unchanged surface
        # cannot prove that the copy actually transferred any pixels.
        pairs = [p for p in json.loads(path.read_text())
                 if p.get('reader') and p.get('changed_bytes', 0) > 0]
        if len(pairs) != 1:
            raise ValueError(f'{frame}: expected one observable copy pair, found {len(pairs)}')
        pair = pairs[0]
        for field in ('first_exact', 'second_exact', 'observed'):
            if not pair.get(field):
                raise ValueError(f'{frame}: {field} failed at {pair["events"]}')
        results.append(dict(frame=frame, **pair))
    return results


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--start', type=int, default=100)
    parser.add_argument('--count', type=int, default=15)
    args = parser.parse_args()
    if args.count < 1:
        parser.error('count must be positive')
    print(json.dumps(check(args.root, args.start, args.count), indent=2))
