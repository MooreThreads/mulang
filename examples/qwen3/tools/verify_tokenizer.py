#!/usr/bin/env python3
"""Exercise the native tokenizer C extension against Hugging Face tokenizers."""
import argparse
import ctypes as c
import random
from tokenizers import Tokenizer

class String(c.Structure):
    _fields_=[('data',c.c_void_p),('length',c.c_uint32)]
class Payload(c.Union):
    _fields_=[('i64',c.c_int64),('string',String)]
class Value(c.Structure):
    _fields_=[('tag',c.c_int),('value',Payload)]
class Error(c.Structure):
    _fields_=[('message',c.c_char_p)]
Call=c.CFUNCTYPE(c.c_bool,c.POINTER(Value),c.c_uint32,c.POINTER(Value),c.POINTER(Error))
class Function(c.Structure):
    _fields_=[('name',c.c_char_p),('arity',c.c_uint32),('tag',c.c_int),('tags',c.c_void_p),('call',Call),('doc',c.c_char_p)]
class Module(c.Structure):
    _fields_=[('version',c.c_uint32),('name',c.c_char_p),('functions',c.POINTER(Function)),('count',c.c_uint32)]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('library');parser.add_argument('table');parser.add_argument('json')
args=parser.parse_args()
lib=c.CDLL(args.library);lib.mulang_ext_init_v1.restype=c.POINTER(Module)
module=lib.mulang_ext_init_v1().contents
functions={module.functions[i].name.decode():module.functions[i].call for i in range(module.count)}
def call(name,*arguments,failure=False):
    values=[];keep=[]
    for argument in arguments:
        v=Value()
        if isinstance(argument,int): v.tag=3;v.value.i64=argument
        else:
            data=argument.encode() if isinstance(argument,str) else argument
            buf=c.create_string_buffer(data);keep.append(buf);v.tag=5;v.value.string=String(c.addressof(buf),len(data))
        values.append(v)
    out=Value();error=Error();ok=functions[name]((Value*len(values))(*values),len(values),c.byref(out),c.byref(error))
    if failure: assert not ok;return
    assert ok,error.message
    if out.tag==3: return out.value.i64
    if out.tag==5: return c.string_at(out.value.string.data,out.value.string.length)

handle=call('open',args.table);reference=Tokenizer.from_file(args.json)
examples=['','The capital of France is',"I'm writing, isn't it? 0123456789",'你好，世界！黑白棋与大模型。',
          'é e\u0301 Å A\u030a', '🙂🚀 こんにちは Ελληνικά العربية', 'a\n\n  b\t\r\n',
          '<|endoftext|>', 'a<|im_start|>user\nhello<|im_end|>\n', '\x00a\u00a0b\u2003c',
          ' ' * 512, 'ab' * 400]
random.seed(730)
alphabet=list('abc XYZ012345  \t\n.,!?é中日🙂')
examples += [''.join(random.choices(alphabet,k=random.randint(1,128))) for _ in range(60)]
for text in examples:
    fields=[int(s) for s in call('_encode',handle,text).split()];ids=fields[1:];assert fields[0]==len(ids)
    expected=reference.encode(text).ids
    assert ids==expected,(repr(text),ids,expected)
    raw=b''.join(call('piece',handle,id) for id in ids)
    assert raw.decode()==reference.decode(expected,skip_special_tokens=False),(text,raw)
call('_encode',handle,b'\xff',failure=True)
call('piece',handle,-1,failure=True)
call('close',handle);call('_encode',handle,'a',failure=True)
print(f'PASS native tokenizer: {len(examples)} cases, NFC, special tokens, raw-byte decoding and errors')
