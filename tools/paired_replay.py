#!/usr/bin/env python3
"""Compare two native benchmark binaries using paired colony replays.

Use tools/run_locked.sh whole taskset -c 12-23 python3 tools/paired_replay.py
OLD NEW OUTPUT --case nov22-session. The inputs stay in local/perf.
Each pair replays a fixed window twice. Randomized, balanced order limits
drift. Each observation is a whole pair, never an individual frame.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import random
import statistics
import subprocess

FIELDS = ('owner_ms', 'replay_wall_ms')
IDENTITY = ('mode', 'grid', 'workers', 'first_frame', 'last_frame', 'frames', 'warmup',
            'frame_seconds', 'fluid_tick_stride', 'options', 'relative_mass_error', 'relative_energy_error',
            'native_substeps', 'rejected_attempts', 'final_owner_fnv')


def median_interval(values, alpha=0.05):
    """Exact order-statistic interval under independent continuous paired differences."""
    data = sorted(values)
    n = len(data)
    tail = 0
    bound = 0
    for k in range((n + 1) // 2):
        tail += math.comb(n, k)
        if 2 * tail > alpha * 2**n:
            break
        bound = k + 1
    if not bound:
        return None
    return [data[bound - 1], data[n - bound]]


def summarize(rows):
    stats = {}
    for name in FIELDS:
        for metric in ('mean', 'p95'):
            pairs = [(a[name][metric], b[name][metric]) for a, b in rows]
            reductions = [100 * (a - b) / a for a, b in pairs]
            stats[f'{name}.{metric}'] = {
                'baseline': statistics.median(a for a, b in pairs),
                'candidate': statistics.median(b for a, b in pairs),
                'faster_pairs': sum(a > b for a, b in pairs),
                'paired_reduction_percent': statistics.median(reductions),
                'median_interval_95': median_interval(reductions),
            }
    return stats


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(record, reference):
    if record['faulted'] is not False:
        raise RuntimeError('Owner fault')
    for key in IDENTITY:
        if record[key] != reference[key]:
            raise RuntimeError(f'Unmatched {key}: {record[key]} vs {reference[key]}')
    # Region thread allocations may adapt to the last measured time. The
    # work done by the solver must stay identical, including retries.
    for key in ('per_frame', 'stepped_cells', 'stepped_regions'):
        if record['flow'][key] != reference['flow'][key]:
            raise RuntimeError(f'Unmatched flow.{key}')
    for field in FIELDS:
        for metric in ('mean', 'p95'):
            value = record[field][metric]
            if not math.isfinite(value) or value <= 0:
                raise RuntimeError(f'Invalid {field}.{metric} timing')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--case', action='append', required=True)
    parser.add_argument('--pairs', type=int, default=16)
    parser.add_argument('--frames', type=int, default=120)
    parser.add_argument('--warmup', type=int, default=10)
    parser.add_argument('--workers', type=int, default=12)
    parser.add_argument('--seed', type=int, default=1164)
    parser.add_argument('--set', action='append', default=[], metavar='KEY=VALUE')
    args = parser.parse_args()
    if args.pairs < 2 or args.pairs % 2:
        parser.error('Use a positive even number of pairs')
    if not 0 <= args.warmup < args.frames or args.workers < 1:
        parser.error('Check workers, frames and warmup')
    if len(set(args.case)) != len(args.case):
        parser.error('Duplicate capture')
    if any(Path(name).name != name or name in ('', '..') for name in args.case):
        parser.error('Expected capture directory names')
    out = args.output
    out.mkdir(parents=True)
    binaries = [args.baseline.resolve(), args.candidate.resolve()]
    meta = {'paths': list(map(str, binaries)), 'sha256': list(map(digest, binaries)),
            'environment': {k: v for k, v in os.environ.items() if k in ('MA_REGION_WORKERS', 'MA_POOL_AWAKE_US')},
            'affinity': sorted(os.sched_getaffinity(0)) if hasattr(os, 'sched_getaffinity') else None,
            'pairs': args.pairs, 'seed': args.seed, 'cases': {}}
    rng = random.Random(args.seed)
    for case in args.case:
        inputs = [Path('local/perf') / case / file for file in ('owner', 'inputs.txt', 'diseases.bin')]
        order = [0, 1] * (args.pairs // 2)
        rng.shuffle(order)
        arguments = ['--owner-replay', *map(str, inputs), '--frames', str(args.frames),
                     '--warmup', str(args.warmup), '--workers', str(args.workers)]
        for setting in args.set:
            arguments.extend(['--set', setting])
        details = {'input_sha256': list(map(digest, inputs)), 'arguments': arguments, 'first_in_pair': order}
        meta['cases'][case] = details
        (out / 'summary.json').write_text(json.dumps(meta, indent=2) + '\n')
        rows = []
        reference = None
        for i, first in enumerate(order):
            pair = {}
            for j in (first, 1 - first):
                path = out / f'{case}-{i:02d}-{j}.json'
                with path.open('w') as stream:
                    subprocess.run([binaries[j], *arguments], stdout=stream, check=True)
                record = json.loads(path.read_text())
                if (record['mode'] != 'owner-replay' or record['frames'] != args.frames or
                        record['warmup'] != args.warmup or record['workers'] != args.workers):
                    raise RuntimeError('Unexpected replay window or worker count')
                if reference is None:
                    reference = record
                check(record, reference)
                pair[j] = record
            rows.append((pair[0], pair[1]))
            print(case, i + 1, 'baseline', pair[0]['owner_ms']['mean'], 'candidate', pair[1]['owner_ms']['mean'], flush=True)
        if list(map(digest, inputs)) != details['input_sha256'] or list(map(digest, binaries)) != meta['sha256']:
            raise RuntimeError('A binary or capture changed during measurement')
        details['outcome'] = {key: reference[key] for key in IDENTITY}
        details['flow'] = {key: reference['flow'][key] for key in ('per_frame', 'stepped_cells', 'stepped_regions')}
        details['measurements'] = summarize(rows)
        print(json.dumps(details['measurements'], indent=2), flush=True)
        (out / 'summary.json').write_text(json.dumps(meta, indent=2) + '\n')


if __name__ == '__main__':
    main()
