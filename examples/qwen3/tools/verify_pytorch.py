#!/usr/bin/env python3
"""Compare native traces and greedy tokens to the original Qwen3 implementation.

The BF16 checkpoint values are promoted exactly to F32, matching Mulang's
current execution dtype. This script is a test oracle, never a runtime backend.
"""
import argparse
from pathlib import Path
import torch
from reasoning_from_scratch.qwen3 import Qwen3Model, QWEN_CONFIG_06_B, KVCache, Qwen3Tokenizer, compute_rope_params

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('source',type=Path,help='musaInfer/qwen3')
parser.add_argument('trace',type=Path,help='QWEN_TRACE prefix')
parser.add_argument('tokens',type=Path,help='QWEN_TOKENS file')
parser.add_argument('--prompt',default='The capital of France is')
args=parser.parse_args()
torch.set_num_threads(4)
torch.manual_seed(0)
config=dict(QWEN_CONFIG_06_B,dtype=torch.float32,context_length=512)
state=torch.load(args.source/'qwen3-0.6B-base.pth',map_location='cpu',weights_only=True,mmap=True)
state={name:value.float() for name,value in state.items()}
with torch.device('meta'):
    model=Qwen3Model(config)
model.load_state_dict(state,assign=True);del state
model.cos,model.sin=compute_rope_params(128,1e6,config['context_length'])
model.eval();cache=KVCache(28)
tokenizer=Qwen3Tokenizer(args.source/'tokenizer-base.json')
ids=tokenizer.encode(args.prompt)
expected=[int(x) for x in args.tokens.read_text().split()]
worst_hidden=0.;worst_logits=0.
current_trace=str(args.trace)
def compare_block(index):
    def hook(module,input,output):
        global worst_hidden
        target=torch.load(f'{current_trace}.block{index}.pt',weights_only=True)['hidden']
        actual=output[0].squeeze(0).detach()
        error=(actual-target).abs().max().item();worst_hidden=max(worst_hidden,error)
        torch.testing.assert_close(actual,target,rtol=2e-3,atol=3e-4)
    return hook
hooks=[block.register_forward_hook(compare_block(i)) for i,block in enumerate(model.trf_blocks)]
with torch.inference_mode():
    input=torch.tensor([ids])
    for step,token in enumerate(expected):
        current_trace=str(args.trace)+(f'.decode{step}' if step else '')
        logits=model(input,cache)[:,-1,:]
        target=torch.load(current_trace+'.logits.pt',weights_only=True)['logits']
        error=(logits-target).abs().max().item();worst_logits=max(worst_logits,error)
        torch.testing.assert_close(logits,target,rtol=2e-3,atol=5e-4)
        predicted=int(logits.argmax())
        assert predicted==token,(step,predicted,token)
        input=torch.tensor([[token]])
        print(f'PASS step {step}: token={token}, max logit error={error:.6g}',flush=True)
for hook in hooks: hook.remove()
print(f'PASS {len(expected)} greedy tokens; max hidden error={worst_hidden:.6g}; max logit error={worst_logits:.6g}')
print(args.prompt+tokenizer.decode(expected))
