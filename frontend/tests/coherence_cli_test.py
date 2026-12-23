"""Coherence across source modules and independent public binary imports."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
def run(*args, error=None, env=None):
    result = subprocess.run([str(compiler), *map(str, args)], capture_output=True,
                            text=True, timeout=90, env=env)
    if error is None:
        assert result.returncode == 0, (args, result.stdout, result.stderr)
        return result.stdout
    assert result.returncode != 0 and error in result.stderr + result.stdout, (args, result.stderr + result.stdout)
    return result.stderr

def strip_private(source, target):
    data = bytearray(source.read_bytes())
    directory = struct.unpack_from('<I', data, 24)[0]
    for i in range(struct.unpack_from('<H', data, 12)[0]):
        entry = directory + 20*i
        if struct.unpack_from('<H', data, entry)[0] == 10:
            struct.pack_into('<H', data, entry, 65000)
    target.write_bytes(data)

with tempfile.TemporaryDirectory(prefix='mulang-coherence-') as directory:
    root = Path(directory)
    def source(name, text):
        path=root/(name+'.ms');path.write_text(text);return path
    source('foreign', '''module foreign;
export trait Read { def get(self:Self):Int; }
export record Box { value:Int }
''')
    source('localtype', '''module localtype;
from foreign import Read;
export record Box { value:Int }
implement Read for Box { def get(self:Self):Int{return self.value;} }
export def make():Box{return Box(7);}
''')
    source('localtrait', '''module localtrait;
from foreign import Box;
export trait Read { def get(self:Self):Int; }
implement Read for Box { def get(self:Self):Int{return self.value+1;} }
export def make():Box{return Box(9);}
''')
    bad=source('orphan', '''module orphan;
from foreign import Box,Read;
implement Read for Box { def get(self:Self):Int{return self.value;} }
''')
    run('--no-cache','--check',bad,'--root',root,error='Orphan trait implementation')
    # Separate compilation must not require source or private checker snapshots.
    for name in ('foreign','localtype','localtrait'):
        run('--no-cache','--build-library',root/(name+'.mlgb'),name,'--root',root)
        strip_private(root/(name+'.mlgb'),root/(name+'-public.mlgb'))
    for name in ('foreign','localtype','localtrait'):(root/(name+'.ms')).unlink()
    args=('--library',root/'localtype-public.mlgb','--library',root/'localtrait-public.mlgb')
    good=source('main','''from foreign import Read;import localtype as t;import localtrait as r;from localtrait import Read as OtherRead;
def a(x:Read):Int{return x.get();}
def b(x:OtherRead):Int{return x.get();}
print(a(t.make()));print(b(r.make()));
''')
    env=dict(os.environ,MULANG_CACHE_DIR=str(root/'cache'))
    assert run(*args,good,env=env)=='7\n10\n'
    assert run(*args,good,env=env)=='7\n10\n'
    assert run('--library',root/'localtrait-public.mlgb','--library',root/'localtype-public.mlgb','--no-cache',good)=='7\n10\n'
    run('--library',root/'foreign-public.mlgb','--no-cache','--check',bad,error='Orphan trait implementation')

    variant=source('variant', '''trait Read{def get(self:Self):Int;}
data Option=None|Some{n:Int};
implement Read for Option{def get(self:Self):Int{return 4;}}
def read(x:Read):Int{return x.get();}print(read(None()));print(read(Some(2)));
''')
    assert run('--no-cache',variant)=='4\n4\n'
    bounded=source('bounded', '''trait Bound{def n(self:Self):Int;}trait Read{def get(self:Self):Int;}
record Box[T:Bound]{value:T}
implement Read for Box[U:Bound]{def get(self:Self):Int{return 1;}}
''')
    run('--no-cache','--check',bounded)
    dependent=source('dependent', """trait Equal[Other]{def eq(self:Self,other:Other):Bool;}
trait Read{def get(self:Self):Int;}
record Pair[T,U:Equal[T]]{a:T,b:U}
implement Read for Pair[A,B:Equal[A]]{def get(self:Self):Int{return 1;}}
""")
    run('--no-cache','--check',dependent)


    # Generic impl heads cover all target parameters, independent of spelling.
    generic=source('generic','''module generic;
export trait Equal[Other] { def eq(self:Self,other:Other):Bool; }
export record Point { value:Int }
implement Equal[Point] for Point { def eq(self:Self,other:Point):Bool{return self.value==other.value;} }
export def same(a:Equal[Point],b:Point):Bool{return a.eq(b);}
export record Box[T] { value:T }
export trait Read { def get(self:Self):Int; }
implement Read for Box[T] { def get(self:Self):Int{return 3;} }
export def read(x:Read):Int{return x.get();}
''')
    run('--no-cache','--build-library',root/'generic.mlgb','generic','--root',root)
    strip_private(root/'generic.mlgb',root/'generic-public.mlgb')
    generic.unlink()
    client=source('client','''import generic as g;
print(g.same(g.Point(1),g.Point(1)));print(g.read(g.Box[Int](2)));print(g.read(g.Box[Bool](true)));
''')
    assert run('--library',root/'generic-public.mlgb','--no-cache',client)=='true\n3\n3\n'

    cases = [
      ('duplicate', '''trait Read {def get(self:Self):Int;} record Box[T]{value:T}
implement Read for Box[T]{def get(self:Self):Int{return 1;}}
implement Read for Box[U]{def get(self:Self):Int{return 2;}}''','Duplicate'),
      ('self_parameter', '''trait Eq {def eq(self:Self,other:Self):Bool;}
record Point {n:Int} implement Eq for Point {def eq(self:Self,other:Self):Bool{return self.n==other.n;}}
def same(a:Eq,b:Eq):Bool{return a.eq(b);}''','object safe'),
      ('nested_self', '''trait Bad {def copies(self:Self):Array[Self];} record Point {n:Int}
implement Bad for Point {def copies(self:Self):Array[Self]{return [self];}}
def copies(x:Bad):Array[Bad]{return x.copies();}''','object safe'),
      ('specialized_head', '''trait Read {def get(self:Self):Int;}record Item{value:Int}record Box[T]{value:T}
implement Read for Box[Item]{def get(self:Self):Int{return 1;}}''','fresh binders'),
      ('stronger_bound', '''trait Bound {def n(self:Self):Int;}trait Read {def get(self:Self):Int;}
record Box[T]{value:T}
implement Read for Box[T:Bound]{def get(self:Self):Int{return 1;}}''','bounds must match'),
      ('repeated_binder', '''trait Read{def get(self:Self):Int;} record Pair[A,B]{a:A,b:B}
implement Read for Pair[T,T]{def get(self:Self):Int{return 1;}}''','Duplicate generic parameter'),
      ('enum_impl', '''enum Kind=A|B;trait Read {def get(self:Self):Int;}
implement Read for Kind {def get(self:Self):Int{return 1;}}''','enum trait implementations'),
    ]
    for name,text,error in cases:
        run('--no-cache','--check',source(name,text),error=error)
print('coherence tests passed')
