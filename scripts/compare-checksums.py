#!/usr/bin/env python3
"""compare-checksums.py <flat-result> <mode-result>...

Compares the output sink's checksums (benchAll -o) of factorized runs against the Flat run of the same queries. Every
argument is an output file of scripts/validate-queries.sh run under flag o (one line per query, ending in
checksum=<hex>). Per mode file and query the verdict is

  OK        ran N/N, no crash, no mismatch, one checksum, equal to Flat's
  CHECKSUM  the checksum differs from Flat's (or the runs disagreed among themselves: several values)
  FAILED    the run itself failed (crash, count mismatch, not run, refused) -- see the line in the mode file
  NOFLAT    Flat has no valid checksum for the query, so nothing to compare against

and the last line per mode file sums them up. Exit status 0 only if every query of every mode file is OK.
"""
import re
import sys

LINE = re.compile(r'^(\S+) ran=(\d+)/(\d+) crashes=(\d+)/\d+ mismatches=(\d+)/\d+(.*)$')


def read(path):
    """query -> (passed, checksums or None, raw line)"""
    rows = {}
    for raw in open(path):
        raw = raw.rstrip('\n')
        if not raw:
            continue
        m = LINE.match(raw)
        if not m:  # "<q> refused <message>" / "<q> genfail exit <rc>"
            rows[raw.split()[0]] = (False, None, raw)
            continue
        q, ran, n, crash, mism, rest = m.groups()
        cs = re.search(r'checksum=(\S+)', rest)
        passed = ran == n and int(n) > 0 and crash == '0' and mism == '0' and 'nocheck' not in rest
        rows[q] = (passed, cs.group(1).split(',') if cs else None, raw)
    return rows


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    flat = read(sys.argv[1])
    all_ok = True
    for path in sys.argv[2:]:
        counts = {'OK': 0, 'CHECKSUM': 0, 'FAILED': 0, 'NOFLAT': 0}
        for q, (passed, cs, raw) in read(path).items():
            fpassed, fcs, _ = flat.get(q, (False, None, ''))
            if not passed or cs is None:
                verdict = 'FAILED'
            elif not fpassed or fcs is None or len(fcs) != 1:
                verdict = 'NOFLAT'
            elif len(cs) != 1 or cs != fcs:
                verdict = 'CHECKSUM'
            else:
                verdict = 'OK'
            counts[verdict] += 1
            if verdict != 'OK':
                all_ok = False
                print(f'{path}\t{q}\t{verdict}\t{raw}')
        print(f'{path}: ' + '  '.join(f'{k} {v}' for k, v in counts.items()))
    sys.exit(0 if all_ok else 1)


if __name__ == '__main__':
    main()
