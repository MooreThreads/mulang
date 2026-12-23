#!/usr/bin/env python3
"""Measure native Qwen loading, time to first token, and cached decoding.

Compilation is excluded. Runs share loaded weights; the first run includes
lazy operator initialization. Python only observes flushed phase markers.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import time


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('model',type=Path)
    parser.add_argument('--prompt',default='The capital of France is')
    parser.add_argument('--tokens',type=int,default=16)
    parser.add_argument('--device',default='musa:0')
    parser.add_argument('--runs',type=int,default=2)
    parser.add_argument('--output',type=Path)
    args=parser.parse_args()
    if args.tokens<2 or args.runs<1: parser.error('need at least two tokens and one run')
    root=Path(__file__).resolve().parents[3]
    source=Path(__file__).with_suffix('.ms')
    bytecode=root/'build/qwen3/benchmark.mlgb'
    bytecode.parent.mkdir(parents=True,exist_ok=True)
    env=dict(os.environ,MULANG_HOME=str(root),MULANG_VM_QUIET='1')
    env['MULANG_CLASSPATH']=f'{root}/examples/qwen3/src:{root}/stdlib'
    env['MULANG_GC_OLD_MAX_BYTES']=env.get('MULANG_COMPILE_HEAP','1073741824')
    subprocess.run([str(root/'bin/mlc'),'--write-bytecode',str(bytecode),str(source)],env=env,check=True,cwd=root)
    env['MULANG_GC_OLD_MAX_BYTES']=os.environ.get('MULANG_GC_OLD_MAX_BYTES','536870912')
    env['OPENBLAS_NUM_THREADS']=os.environ.get('OPENBLAS_NUM_THREADS','4')
    command=[str(root/'build/vm/mulang-vm'),str(bytecode),str(args.model.resolve()),args.prompt,
             str(args.tokens),args.device,str(args.runs)]
    launched=time.perf_counter();initialized=None;loaded=None;prompt_tokens=None;current=None;runs=[];actual_device=None
    process=subprocess.Popen(command,env=env,cwd=root,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
    for line in iter(process.stderr.readline,b''):
        now=time.perf_counter();fields=line.decode(errors='replace').strip().split()
        if fields[:2]==['BENCH','init']: initialized=now
        elif fields[:2]==['BENCH','loaded']:
            loaded=now;prompt_tokens=int(fields[2]);print(f'Loaded: {loaded-initialized:.3f}s; prompt={prompt_tokens} tokens',flush=True)
        elif fields[:2]==['BENCH','device']:
            actual_device='cpu' if fields[2]=='1' else 'musa:'+fields[3]
            print(f'Device: {actual_device}',flush=True)
        elif fields[:2]==['BENCH','start']: current={'start':now,'events':[],'ids':[]}
        elif fields[:2]==['BENCH','token']:
            current['events'].append(now);current['ids'].append(int(fields[2]))
            if len(current['events'])==1: print(f'Run {len(runs)} first token: {now-current["start"]:.3f}s',flush=True)
        elif fields[:2]==['BENCH','end']:
            events=current['events'];assert len(events)>=2,'generation ended before two tokens'
            elapsed=events[-1]-current['start'];decode=events[-1]-events[0]
            result={'run':len(runs),'generated_tokens':len(events),
                    'first_token_s':events[0]-current['start'],'generation_s':elapsed,
                    'decode_s':decode,'decode_tokens_per_s':(len(events)-1)/decode,
                    'generation_tokens_per_s':len(events)/elapsed,
                    'token_ids':current['ids']}
            runs.append(result);print(json.dumps(result),flush=True)
        elif fields[:2]==['BENCH','transfers']:
            runs[-1]['host_to_device_bytes']=int(fields[2]);runs[-1]['device_to_host_bytes']=int(fields[3]);runs[-1]['synchronizations']=int(fields[4])
            print(f'Transfers: H2D={fields[2]} bytes, D2H={fields[3]} bytes, waits={fields[4]}',flush=True)
        elif fields[:2]!=['BENCH','released']: print(line.decode(errors='replace').rstrip(),flush=True)
    status=process.wait();finished=time.perf_counter()
    if status: raise SystemExit(status)
    assert len(runs)==args.runs,(len(runs),args.runs)
    result={'device':args.device,'actual_device':actual_device,'batch_size':1,'dtype':'F32','prompt_tokens':prompt_tokens,
            'load_s':loaded-initialized,'process_s':finished-launched,'runs':runs}
    if args.output: args.output.write_text(json.dumps(result,indent=2)+'\n')
    print(f'Completed: {finished-launched:.3f}s (compilation excluded)',flush=True)


if __name__=='__main__': main()
