#!/usr/bin/env python3
"""Eager PyTorch/MUSA baseline using the original reasoning_from_scratch model.

Matches benchmark.py: same prompt, KV cache, batch=1, CPU token consumption,
no extra forward after the final output, and compilation/loading excluded.
"""
import argparse
import gc
import json
from pathlib import Path
import time
import torch
import torch_musa
from reasoning_from_scratch.qwen3 import Qwen3Model,QWEN_CONFIG_06_B,Qwen3Tokenizer,KVCache,compute_rope_params

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('source',type=Path)
parser.add_argument('--prompt',default='The capital of France is')
parser.add_argument('--tokens',type=int,default=16)
parser.add_argument('--runs',type=int,default=2)
parser.add_argument('--dtype',choices=['float32','bfloat16'],default='float32')
parser.add_argument('--output',type=Path)
args=parser.parse_args()
if args.tokens<2 or args.runs<1:parser.error("need at least two tokens and one run")
torch.set_num_threads(4)
assert torch.musa.is_available(),'MUSA device required'
dtype=getattr(torch,args.dtype)
tokenizer=Qwen3Tokenizer(args.source/'tokenizer-base.json');ids=tokenizer.encode(args.prompt)
config=dict(QWEN_CONFIG_06_B,dtype=dtype,context_length=len(ids)+args.tokens+1)
state=torch.load(args.source/'qwen3-0.6B-base.pth',map_location='cpu',weights_only=True,mmap=True)
state={name:value.to(torch.float32 if name.endswith('.scale') else dtype) for name,value in state.items()}
with torch.device('meta'):model=Qwen3Model(config)
model.load_state_dict(state,assign=True);del state
model.cos,model.sin=compute_rope_params(128,1e6,config['context_length'])
model.to('musa').eval();gc.collect();torch.musa.synchronize()
input=torch.tensor([ids],device='musa');runs=[]
with torch.inference_mode():
    for run in range(args.runs):
        cache=KVCache(28);model.reset_kv_cache();events=[];tokens=[]
        torch.musa.synchronize();start=time.perf_counter()
        logits=model(input,cache)[:,-1,:]
        for i in range(args.tokens):
            token=int(logits.argmax().item());events.append(time.perf_counter());tokens.append(token)
            if token==151643 or i+1==args.tokens:break
            logits=model(torch.tensor([[token]],device='musa'),cache)[:,-1,:]
        elapsed=events[-1]-start;decode=events[-1]-events[0]
        result={'run':run,'generated_tokens':len(tokens),'first_token_s':events[0]-start,
                'generation_s':elapsed,'generation_tokens_per_s':len(tokens)/elapsed,
                'decode_tokens_per_s':(len(tokens)-1)/decode,'token_ids':tokens}
        runs.append(result);print(json.dumps(result),flush=True)
result={'device':torch.musa.get_device_name(0),'torch':torch.__version__,
        'dtype':args.dtype,'batch_size':1,'prompt_tokens':len(ids),'runs':runs}
if args.output:args.output.write_text(json.dumps(result,indent=2)+'\n')
print(tokenizer.decode(runs[-1]['token_ids']),flush=True)
