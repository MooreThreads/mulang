"""P1-05 declaration headers, recursive signatures and source-order values."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
compiler=Path(sys.argv[1]).resolve()
stdlib=Path(__file__).resolve().parents[2]/'stdlib'
def run(*args,error=None,env=None):
    result=subprocess.run([str(compiler),*map(str,args),'--root',str(stdlib)],text=True,capture_output=True,timeout=90,env=env)
    if error is None:
        assert result.returncode==0,(args,result.stdout,result.stderr)
        return result.stdout
    assert result.returncode and error in result.stdout+result.stderr,(args,result.stdout,result.stderr)
def public(source,target):
    data=bytearray(source.read_bytes());directory=struct.unpack_from('<I',data,24)[0]
    for i in range(struct.unpack_from('<H',data,12)[0]):
        entry=directory+20*i
        if struct.unpack_from('<H',data,entry)[0]==10:struct.pack_into('<H',data,entry,65000)
    target.write_bytes(data)
with tempfile.TemporaryDirectory(prefix='mulang-declaration-phases-') as directory:
    root=Path(directory)
    def source(name,text):
        p=root/(name+'.ms');p.write_text(text);return p
    main=source('main','''print(even([1,2],4));print(odd([1],3));
val first=length;print(first([1,2,3]));
print(inferred(5)); print(inferred_later(7)); print(identity[Int](9));
print(EStep(OStep(EDone())));
print(Next[Int](More[Int](End[Int]())));
print(Node(Payload(7)).value.n);
print(use_alias([1,2]));
def even(xs:Array[Int],n:Int):Bool{if(n==0){return true;}return odd(xs,n-1);}
def odd(xs:Array[Int],n:Int):Bool{if(n==0){return false;}return even(xs,n-1);}
def length(xs:Array[Int]):Int{return xs.length();}
def inferred(x:Int){return inferred_later(x);}
def inferred_later(x:Int){return x+1;}
def identity[T](x:T){return x;}
data Even=EDone|EStep{next:Odd};data Odd=OStep{next:Even};
data A[T]=End|Next{b:B[T]};data B[U]=More{a:A[U]};
record Node{value:Payload}record Payload{n:Int}
def use_alias(x:Items):Int{return x.length();}type Items=Array[Int];
''')
    expected='true\ntrue\n3\n6\n8\n9\nEStep { next = OStep { next = EDone {  } } }\nNext { b = More { a = End {  } } }\n7\n2\n'
    assert run('--no-cache',main)==expected
    env=dict(os.environ,MULANG_CACHE_DIR=str(root/'cache'))
    assert run(main,env=env)==expected
    assert run(main,env=env)==expected
    # Public library signatures and recursive fields reconstruct with no source.
    library=source('recursive','''module recursive;
export def count(x:Left):Int{match(x){case Done=>{return 0;}case Step{right=r}=>{return right_count(r)+1;}}}
def right_count(x:Right):Int{match(x){case Back{left=l}=>{return count(l);}}}
export data Left=Done|Step{right:Right};export data Right=Back{left:Left};
export def make():Left{return Step(Back(Done()));}
export def first[T](x:T,n:Int):T{if(n==0){return x;}return second[T](x,n-1);}
def second[U](x:U,n:Int):U{return first[U](x,n);}
export def inferred(x:Int){return helper(x);}def helper(x:Int){return x+2;}
''')
    run('--no-cache','--build-library',root/'recursive.mlgb','recursive','--root',root)
    public(root/'recursive.mlgb',root/'recursive-public.mlgb');library.unlink()
    client=source('client','import recursive as r;print(r.count(r.make()));print(r.first[Int](5,2));print(r.inferred(6));')
    for suffix in ('','-public'):
        assert run('--library',root/f'recursive{suffix}.mlgb','--no-cache',client)=='1\n5\n8\n'
    peer = source('peer', 'module peer;export def size(x:Array[Int]):Int{return helper(x);}def helper(x:Array[Int]):Int{return x.length();}')
    run('--no-cache', '--build-library', root/'peer.mlgb', 'peer', '--root', root)
    public(root/'peer.mlgb', root/'peer-public.mlgb')
    peer.unlink()
    for imports in ('import recursive as r;import peer as p;', 'import peer as p;import recursive as r;'):
        reordered = source('reordered', imports + 'print(r.count(r.make()));print(p.size([1,2]));')
        for libraries in (('recursive', 'peer'), ('peer', 'recursive')):
            args = [arg for name in libraries for arg in ('--library', root/f'{name}-public.mlgb')]
            assert run(*args, '--no-cache', reordered) == '1\n2\n'
    mutual_records = source('mutual_records',
        'record West{east:East}record East{west:West}var w:West;var e:East;print(0);')
    assert run('--no-cache', mutual_records) == '0\n'
    # Values are never hoisted, while function code references can be forward.
    order=source('order','var n=0;def next():Int{n+=1;return n;}val a=next();val b=next();print(a);print(b);')
    assert run('--no-cache',order)=='1\n2\n'
    local=source('local','def first(x:Int){def later(x:Int):Int{return x;}return later(x);}def later(x:Int){return first(x);}print(first(3));')
    assert run('--no-cache',local)=='3\n'
    shadow = source('shadow', '\n'.join([
        'def one(x:Int){val two=$y:Int=>y;return two(x);}',
        'def two(x:Int){return one(x);}',
        'def loop(x:Int){var n=0;for(loop in [x]){n+=loop;}return n;}',
        'def tuple(x:Int){val (tuple,n)=(x,2);return tuple+n;}',
        'print(two(3));print(loop(4));print(tuple(5));',
    ]))
    assert run('--no-cache', shadow) == '3\n4\n7\n'
    generic_value = source('generic_value',
        'val offset=2;print(add[Int](0,3));def add[T](x:T,n:Int):Int{return n+offset;}')
    assert run('--no-cache', generic_value) == '5\n'
    forward_external = source('forward_external',
        'def call():Int{return native(1);}extern def native(x:Int):Int;')
    run('--no-cache', '--check', forward_external)
    constructor = source('constructor',
        'val make=Later;print(make(3));data Box=Later{n:Int};')
    assert run('--no-cache', constructor) == 'Later { n = 3 }\n'
    cases=[
      ('cycle','def first(x:Int){return second(x);}def second(x:Int):Int{return first(x);}','Recursive function group requires explicit'),
      ('cycle_parameter','def first(x):Int{return second(x);}def second(x:Int):Int{return first(x);}','Expected :'),
      ('self','def self(x:Int){return self(x);}','Recursive function group requires explicit'),
      ('generic_cycle','def first[T](x:T){return second[T](x);}def second[U](x:U):U{return first[U](x);}','Recursive function group requires explicit'),
      ('mixed_cycle','def first(x:Int){return second[Int](x);}def second[T](x:T):Int{return first(1);}','Recursive function group requires explicit'),
      ('alias_cycle','type A=B;type B=A;','Cyclic type alias'),
      ('duplicate','record A{n:Int}data A=End;','Duplicate'),
      ('duplicate_function','def f(x:Int):Int{return x;}def f(x:Int):Int{return x;}','Duplicate'),
      ('duplicate_extern','extern def f(x:Int):Int;def f(x:Int):Int{return x;}','Duplicate'),
      ('value_forward','val x=y;val y=1;','Unbound variable'),
      ('value_use','print(y);val y=1;','Unbound variable'),
      ('unbound_body','def bad(x:Int):Int{return missing(x);}','Unbound variable'),
      ('late_value','def bad():Int{return y;}val y=1;print(bad());','Unbound variable'),
    ]
    for name,text,error in cases:run('--no-cache',source(name,text),error=error)
    runtime=source('runtime','print(read());val y=1;def read():Int{return y;}')
    run('--no-cache',runtime,error='before initialization')
print('declaration phase tests passed')
