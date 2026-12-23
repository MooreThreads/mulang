"""Static bound specialization, portable templates and dynamic trait values."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler=Path(sys.argv[1]).resolve()
def run(*args, error=None, env=None):
    value=subprocess.run([str(compiler),*map(str,args)],text=True,capture_output=True,timeout=90,env=env)
    if error is None:
        assert value.returncode==0,(args,value.stdout,value.stderr)
        return value.stdout
    assert value.returncode!=0 and error in value.stdout+value.stderr,(args,value.stdout,value.stderr)

def public(source,target):
    data=bytearray(source.read_bytes());directory=struct.unpack_from('<I',data,24)[0]
    for i in range(struct.unpack_from('<H',data,12)[0]):
        entry=directory+i*20
        if struct.unpack_from('<H',data,entry)[0]==10:struct.pack_into('<H',data,entry,65000)
    target.write_bytes(data)

with tempfile.TemporaryDirectory(prefix='mulang-bound-specialization-') as directory:
    root=Path(directory)
    def write(name,text):
        file=root/(name+'.ms');file.write_text(text);return file
    write('api','''module api;
export trait Read {def get(self:Self):Int;}
export trait Other {def get(self:Self):Int;}
export trait Copy {def copy(self:Self):Self;}
export trait Equal[Other] {def eq(self:Self,other:Other):Bool;}
export trait Same {def same(self:Self,other:Self):Bool;}
''')
    write('generic','''module generic;
from api import Read,Other,Copy,Equal,Same;
export def read[T:Read](x:T):Int {return x.get();}
export def inferred[T:Read](x:T){return x.get();}
export def forward[T:Read](x:T):Int{return read(x);}
export def plus[T:Read](x:T,n:Int):Int{return read(x)+n;}
export def saved[T:Read](x:T):Int->Int {return $n:Int=>read(x)+n;}
export def different[T:Read,U:Other](x:T,y:U):Int{return x.get()+y.get();}
export def copy[T:Copy](x:T):T{return x.copy();}
export def equal[T:Equal[Int]](x:T,n:Int):Bool{return x.eq(n);}
export def wrong[T:Equal[Bool]](x:T):Bool{return x.eq(true);}
export def same[T:Same](x:T,y:T):Bool{return x.same(y);}
export def recursive[T:Read](x:T,n:Int):Int{if(n==0){return read(x);}return recursive(x,n-1);}
''')
    write('types','''module types;
from api import Read,Other,Copy,Equal,Same;
export record Box {value:Int}
implement Box {def get(self:Self):Int{return 1000;}}
implement Read for Box{def get(self:Self):Int{return self.value;}}
implement Other for Box{def get(self:Self):Int{return self.value+100;}}
implement Copy for Box{def copy(self:Self):Self{return Box(self.value+1);}}
implement Equal[Int] for Box{def eq(self:Self,other:Int):Bool{return self.value==other;}}
implement Same for Box{def same(self:Self,other:Self):Bool{return self.value==other.value;}}
export record Counter {value:Int}
implement Read for Counter{def get(self:Self):Int{return self.value+10;}}
''')
    main=write('main','''import generic as g;from types import Box,Counter;from api import Read;
print(g.inferred(Box(6)));print(g.read(Box(7)));print(g.read(Counter(2)));print(g.forward(Box(9)));
val f=g.read[Box];print(f(Box(3)));val p=g.plus[Box](Box(4));print(p(5));
val closure=g.saved(Box(6));print(closure(2));
print(g.different(Box(1),Box(2)));print(g.copy(Box(8)).value);
print(g.equal(Box(3),3));print(g.same(Box(3),Box(3)));print(g.recursive(Box(5),4));
def dynamic(x:Read):Int{return g.read[Read](x);}print(dynamic(Box(12)));
''')
    expected='6\n7\n12\n9\n3\n9\n8\n103\n9\ntrue\ntrue\n5\n12\n'
    assert run('--no-cache',main,'--root',root)==expected
    # Binary source-independent specialization, with Core as the body carrier.
    for name in ('generic','types'):
        run('--no-cache','--build-library',root/(name+'.mlgb'),name,'--root',root)
        public(root/(name+'.mlgb'),root/(name+'-public.mlgb'))
    for name in ('api','generic','types'):(root/(name+'.ms')).unlink()
    assert run('--library',root/'generic.mlgb','--library',root/'types.mlgb','--no-cache',main)==expected
    args=('--library',root/'generic-public.mlgb','--library',root/'types-public.mlgb')
    env=dict(os.environ,MULANG_CACHE_DIR=str(root/'cache'))
    assert run(*args,main,env=env)==expected
    assert run(*args,main,env=env)==expected
    assert run('--library',root/'types-public.mlgb','--library',root/'generic-public.mlgb','--no-cache',main)==expected
    dump=run(*args,'--no-cache','--print-core',main)
    assert '@bound:' in dump
    # Resulting libraries preserve templates for new types in later consumers.
    run(*args,'--no-cache','--build-library',root/'merged.mlgb',main)
    public(root/'merged.mlgb',root/'merged-public.mlgb')
    later=write('later','''from api import Read;import generic as g;
record Later {value:Int}implement Read for Later{def get(self:Self):Int{return self.value+20;}}
print(g.forward(Later(2)));
''')
    assert run('--library',root/'merged-public.mlgb','--no-cache',later)=='22\n'
    bad=write('bad','''import generic as g;record Nope{value:Int}print(g.read(Nope(1)));''')
    run(*args,'--no-cache',bad,error='bound')
    wrong=write('wrong','import generic as g;from types import Box;print(g.wrong(Box(1)));')
    run(*args,'--no-cache',wrong,error='bound')
    invalid=write('invalid', 'from api import Read; def invalid[T:Read](x:T):Int{return x.missing();}')
    run(*args,'--no-cache','--check',invalid,error='missing')
print('bound specialization tests passed')
