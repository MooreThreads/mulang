#!/usr/bin/env python3
"""Measure checkpoint loading and first/repeated inference in fresh processes."""
import argparse
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import platform
import re
import subprocess
import time

ROOT = Path(__file__).resolve().parents[3]
FLAGS = ('OTHELLO_PROFILE', 'OTHELLO_PROFILE_SYNC', 'MULANG_TENSOR_PROFILE',
         'MULANG_TENSOR_PROFILE_TRACE', 'MULANG_DEBUG_TIMING', 'MULANG_DEBUG')


def detailed_timings(text):
    """Keep launch wall times separate from synchronized layer timings."""
    startup = {}
    forwards = []
    current = None
    for line in text.splitlines():
        match = re.fullmatch(r'OTHELLO_ITERATION (\d+) begin', line)
        if match:
            current = {'iteration': int(match[1]), 'stages_ms': {}, 'native_calls_ms': {}}
            forwards.append(current)
            continue
        match = re.fullmatch(r'TENSOR_TRACE (\S+) start_ns=(\d+) seconds=([0-9.]+)', line)
        if match:
            destination = startup if current is None else current['native_calls_ms']
            destination.setdefault(match[1], []).append(float(match[3])*1000)
            continue
        match = re.fullmatch(r'OTHELLO_PROFILE group=(\S+) start_ns=(\d+) stage=(\S+) elapsed_ns=(\d+) total_ns=(\d+)', line)
        if match:
            if match[1] == 'forward' and current is not None:
                current['stages_ms'][match[3]] = int(match[4])/1e6
            elif current is None:
                startup.setdefault(f'{match[1]}.{match[3]}', []).append(int(match[4])/1e6)
    return {'startup_details_ms': startup, 'forwards': forwards}


def run_profile(args):
    bytecode = ROOT / 'build/mugame/othello_profile.mlgb'
    environment = dict(os.environ, MULANG_HOME=str(ROOT), OPENBLAS_NUM_THREADS='1',
                       MULANG_GC_OLD_MAX_BYTES='1073741824')
    for flag in FLAGS:
        environment.pop(flag, None)
    if not args.no_build:
        subprocess.run(['cmake', '--build', str(ROOT/'build/vm'), '--parallel', '4',
                        '--target', 'mulang_ext_std_time', 'mulang_ext_std_tensor',
                        'mulang_ext_std_tensor_resident'], check=True, env=environment)
        bytecode.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(ROOT/'bin/mlc'), '--write-bytecode', str(bytecode),
                        str(ROOT/'examples/mugame/othello_profile.ms')], check=True,
                       env=dict(environment, MULANG_CLASSPATH=f'{ROOT}/examples/mugame:{ROOT}/stdlib'))
    if not bytecode.is_file():
        raise RuntimeError('profile bytecode is missing; run without --no-build')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    summary = {'device_requested': args.device, 'model': str(args.model.resolve()),
               'model_bytes': args.model.stat().st_size,
               'platform': platform.platform(), 'machine': platform.machine(),
               'openblas_threads': 1, 'runs': [],
               'notes': ['Fresh processes; OS/driver caches are not flushed.',
                         'Trace times are host wall time; nested scopes overlap.',
                         'Sync mode inserts layer barriers and changes scheduling.',
                         'The device probe overlaps the background checkpoint load.']}
    reference = None
    for mode in args.modes:
        configured = dict(environment, OTHELLO_DEVICE=args.device, MULANG_VM_QUIET='1')
        if mode != 'baseline':
            configured.update(OTHELLO_PROFILE='1', MULANG_TENSOR_PROFILE_TRACE='1')
        if mode == 'sync':
            configured['OTHELLO_PROFILE_SYNC'] = '1'
        command = [str(ROOT/'build/vm/mulang-vm'), str(bytecode),
                   str(args.model.resolve()), str(args.iterations)]
        print(f'Profiling {args.device} / {mode}; logs: {output}', flush=True)
        begin = time.perf_counter()
        with (output/f'{mode}.jsonl').open('w') as stdout, (output/f'{mode}.stderr.log').open('w') as stderr:
            try:
                result = subprocess.run(command, cwd=ROOT, env=configured, stdout=stdout,
                                        stderr=stderr, timeout=args.timeout)
                status = result.returncode
            except subprocess.TimeoutExpired:
                status = 'timeout'
        run = {'mode': mode, 'status': status, 'process_seconds': time.perf_counter()-begin}
        summary['runs'].append(run)
        if status != 0:
            (output/'summary.json').write_text(json.dumps(summary, indent=2)+'\n')
            raise RuntimeError(f'{mode} failed ({status}); see {output/f"{mode}.stderr.log"}')
        events = [json.loads(line) for line in (output/f'{mode}.jsonl').read_text().splitlines() if line.strip()]
        predictions = [event for event in events if event['event'] == 'inference']
        if len(predictions) != args.iterations:
            raise RuntimeError('missing inference measurements')
        actual = next(event['name'] for event in events if event['event'] == 'device')
        run.update(device_actual=actual,
                   phases_ms={event['name']: event['elapsed_ns']/1e6 for event in events if event['event'] == 'phase'},
                   inference_ms=[event['elapsed_ns']/1e6 for event in predictions])
        if reference is None:
            reference = predictions[0]
        errors = []
        for prediction in predictions:
            expected = reference['policy']+[reference['value']]
            observed = prediction['policy']+[prediction['value']]
            if len(prediction['policy']) != 65 or not all(math.isfinite(value) for value in observed):
                raise RuntimeError('invalid prediction')
            errors.extend(abs(a-b) for a, b in zip(expected, observed))
            if not all(math.isclose(a, b, rel_tol=2e-4, abs_tol=1e-5) for a, b in zip(expected, observed)):
                raise RuntimeError('profiling changed the prediction')
        run['max_output_difference'] = max(errors)
        print(json.dumps(run, ensure_ascii=False), flush=True)
        run.update(detailed_timings((output/f'{mode}.stderr.log').read_text()))
        (output/'summary.json').write_text(json.dumps(summary, indent=2)+'\n')
    print(f'Report: {output / "summary.json"}', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--device', default='musa:0', help='explicit device; GPU failures never fall back silently')
    parser.add_argument('--model', type=Path, default=ROOT/'build/othello/alphazero.pt')
    parser.add_argument('--iterations', type=int, default=3, choices=range(2, 101), metavar='2..100')
    parser.add_argument('--modes', nargs='+', choices=['baseline', 'trace', 'sync'], default=['baseline', 'trace', 'sync'])
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--no-build', action='store_true', help='run already built native modules and bytecode')
    parser.add_argument('--output', type=Path, default=ROOT/'build/othello'/datetime.now(timezone.utc).strftime('profile-%Y%m%d-%H%M%S-%f'))
    arguments = parser.parse_args()
    if not arguments.model.is_file():
        parser.error('import the Othello checkpoint first')
    try:
        run_profile(arguments)
    except (RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')
