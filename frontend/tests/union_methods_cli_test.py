"""P1-04: checked common methods, Self dispatch and portable library calls."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
stdlib = Path(__file__).resolve().parents[2] / 'stdlib'

def run(*args, error=None, env=None, output=None):
    p = subprocess.run([str(compiler), *map(str, args), '--root', str(stdlib)],
                       capture_output=True, text=True, timeout=90, env=env)
    if error is None:
        assert p.returncode == 0, (args, p.stdout, p.stderr)
    else:
        assert p.returncode != 0 and error in p.stdout + p.stderr, (args, p.stdout, p.stderr)
    if output is not None:
        assert p.stdout == output, (args, p.stdout, output, p.stderr)
    return p.stdout

def public(source, target):
    data = bytearray(source.read_bytes())
    directory = struct.unpack_from('<I', data, 24)[0]
    for i in range(struct.unpack_from('<H', data, 12)[0]):
        entry = directory + i * 20
        if struct.unpack_from('<H', data, entry)[0] == 10:
            struct.pack_into('<H', data, entry, 65000)
    target.write_bytes(data)

providers = '''
record Text{value:Int}
record Bytes{value:Int}
implement Text {
 def size(self:Self):Int{return self.value;}
 def foo(self:Self,other:Text):Int{return self.value+other.value;}
 def plus(self:Self,other:Self,n:Int):Int{return self.value+other.value+n;}
 def copy(self:Self):Self{return Text(self.value);}
 def curry(self:Self,n:Int):Int->Int{return $k:Int=>self.value+n+k;}
 def __eq__(self:Self,other:Self):Bool{return self.value==other.value;}
 def __ne__(self:Self,other:Self):Bool{return self.value!=other.value;}
}
implement Bytes {
 def size(self:Self):Int{return self.value+1;}
 def foo(self:Self,other:Bytes):Int{return self.value+other.value+1;}
 def plus(self:Self,other:Self,n:Int):Int{return self.value+other.value+n+1;}
 def copy(self:Self):Self{return Bytes(self.value);}
 def curry(self:Self,n:Int):Int->Int{return $k:Int=>self.value+n+k+1;}
 def __eq__(self:Self,other:Self):Bool{return self.value==other.value;}
 def __ne__(self:Self,other:Self):Bool{return self.value!=other.value;}
}
'''
with tempfile.TemporaryDirectory(prefix='mulang-union-methods-') as tmp:
    root = Path(tmp)
    def source(name, text):
        path = root / (name + '.ms')
        path.write_text(text)
        return path
    main = source('main', providers + '''
def check(x:Text|Bytes,y:Text|Bytes):Unit{print(x==y);print(x!=y);print(x.size());}
check(Text(3),Text(3));check(Bytes(3),Bytes(4));check(Text(3),Bytes(3));
def combine(x:Text|Bytes,y:Text|Bytes):Int{return x.foo(y);}
print(combine(Text(2),Text(4)));print(combine(Bytes(2),Bytes(4)));
def copied(x:Text|Bytes):Int{return x.copy().size();}
print(copied(Text(7)));print(copied(Bytes(7)));
var x:Text|Bytes=Text(3);val f=x.foo;val partial=x.plus(Text(4));x=Bytes(8);
print(f(Text(2)));print(partial(2));
def curried(x:Text|Bytes):Int{return x.curry(2)(3);}
print(curried(Text(4)));print(curried(Bytes(4)));
def scalar(x:Int|Float|Double|Bool|String|Unit,y:Int|Float|Double|Bool|String|Unit):Unit{print(x==y);print(x!=y);}
scalar(1,1);scalar(1,1.0f);scalar(1.0f,1.0);scalar(true,true);scalar("x","x");scalar(unit,unit);
record One{n:Int}record Two{n:Int}
def identity(x:One|Two,y:One|Two):Bool{return x==y;}
val a=One(1);print(identity(a,a));print(identity(a,One(1)));print(identity(a,Two(1)));
var order=0;
def left():Text|Bytes{order=order*10+1;return Text(1);}
def right():Text|Bytes{order=order*10+2;return Bytes(1);}
print(left()==right());print(order);
''')
    expected = '\n'.join(map(str, [
        'true','false',3,'false','true',4,'false','true',3,6,7,7,8,5,9,9,10,
        'true','false','false','true','false','true','true','false','true','false','true','false',
        'true','false','false','false',12,
    ])) + '\n'
    run('--no-cache', main, output=expected)
    env = dict(os.environ, MULANG_CACHE_DIR=str(root / 'cache'))
    run(main, env=env, output=expected)
    run(main, env=env, output=expected)
    bad = source('bad', providers + '''
def a():Text|Bytes{print(1);return Text(2);}
def b():Text|Bytes{print(2);return Bytes(3);}
print(a().foo(b()));
''')
    run('--no-cache', bad, error='Self argument has a different runtime member', output='1\n2\n')
    shared = source('shared', '''
def length(x:Array[Int]|Array[String]):Int{return x.length();}
print(length([1,2]));print(length(["s"]));
record Box[T]{value:T}implement Box[T]{def size(self:Self):Int{return 7;}}
def generic_box(x:Box[Int]|Box[String]):Int{return x.size();}
print(generic_box(Box(1)));print(generic_box(Box("s")));
''')
    run('--no-cache', shared, output='2\n1\n7\n7\n')
    iterable = source('iterable', '''
record I{xs:Array[Int],var n:Int}
implement I{
 def has_next(self:Self):Bool{return self.n<self.xs.length();}
 def next(self:Self):Int{val v=self.xs[self.n];self.n+=1;return v;}
}
record A{xs:Array[Int]}record B{xs:Array[Int]}
implement A{def iter(self:Self):I{return I(self.xs,0);}}
implement B{def iter(self:Self):I{return I(self.xs,0);}}
def sum(x:A|B):Int{var n=0;for(v in x){n+=v;}return n;}
print(sum(A([1,2,3])));print(sum(B([4,5])));
''')
    run('--no-cache', iterable, output='6\n9\n')
    data = source('data', '''
data A=First|Second{n:Int};data B=Third|Fourth{n:Int};
implement A{def same(self:Self,other:Self):Int{return 1;}def __eq__(self:Self,other:Self):Bool{return true;}}
implement B{def same(self:Self,other:Self):Int{return 2;}def __eq__(self:Self,other:Self):Bool{return false;}}
def same(a:A|B,b:A|B):Int{return a.same(b);}
def eq(a:A|B,b:A|B):Bool{return a==b;}
print(same(First(),Second(3)));print(same(Third(),Fourth(4)));
print(eq(First(),Second(3)));print(eq(Third(),Fourth(4)));print(eq(First(),Third()));
''')
    run('--no-cache', data, output='1\n2\ntrue\nfalse\nfalse\n')
    effects = source('effects', '''
record A{n:Int}record B{n:Int}
implement A{def __eq__(self:Self,b:Self):Bool{print(7);return true;}def __ne__(self:Self,b:Self):Bool{print(8);return false;}}
implement B{def __eq__(self:Self,b:Self):Bool{print(9);return true;}def __ne__(self:Self,b:Self):Bool{print(10);return false;}}
def test(a:A|B,b:A|B):Unit{print(a==b);print(a!=b);}
test(A(1),B(1));test(B(1),B(2));
''')
    run('--no-cache', effects, output='false\ntrue\n9\ntrue\n10\nfalse\n')
    cases = [
        ('missing', 'record A{}record B{}implement A{def foo(self:Self):Int{return 1;}}def f(x:A|B):Int{return x.foo();}', 'Unknown method'),
        ('signature', 'record A{}record B{}implement A{def foo(self:Self,x:Int):Int{return x;}}implement B{def foo(self:Self,x:String):Int{return 0;}}def f(x:A|B):Int{return x.foo(1);}', 'signatures disagree'),
        ('return', 'record A{}record B{}implement A{def foo(self:Self):Int{return 1;}}implement B{def foo(self:Self):String{return "s";}}def f(x:A|B):Int{return x.foo();}', 'signatures disagree'),
        ('mixed_self', 'record A{}record B{}implement A{def foo(self:Self,x:Self):Int{return 1;}}implement B{def foo(self:Self,x:A):Int{return 1;}}def f(x:A|B):Int{return x.foo(A());}', 'signatures disagree'),
        ('eq_missing', 'record A{}record B{}implement A{def __eq__(self:Self,x:Self):Bool{return true;}}def f(x:A|B,y:A|B):Bool{return x==y;}', 'missing on some members'),
        ('ne_missing', 'record A{}record B{}implement A{def __ne__(self:Self,x:Self):Bool{return true;}}def f(x:A|B,y:A|B):Bool{return x!=y;}', 'missing on some members'),
        ('eq_result', 'record A{}record B{}implement A{def __eq__(self:Self,x:Self):Int{return 1;}}implement B{def __eq__(self:Self,x:Self):Int{return 1;}}def f(x:A|B,y:A|B):Bool{return x==y;}', 'return Bool'),
        ('eq_argument', 'record A{}record B{}implement A{def __eq__(self:Self,x:Int):Bool{return true;}}implement B{def __eq__(self:Self,x:String):Bool{return true;}}def f(x:A|B,y:A|B):Bool{return x==y;}', 'signatures disagree'),
        ('erased', 'record A[T]{n:T}implement A[T]{def foo(self:Self,other:Self):Int{return 1;}}def f(x:A[Int]|A[String],y:A[Int]|A[String]):Int{return x.foo(y);}', 'cannot be reliably distinguished'),
        ('nested_self', 'record A{}record B{}implement A{def foo(self:Self,x:Array[Self]):Int{return 1;}}implement B{def foo(self:Self,x:Array[Self]):Int{return 1;}}def f(x:A|B):Int{return x.foo([A()]);}', 'signatures disagree'),
    ]
    for name, text, error in cases:
        run('--no-cache', source(name, text), error=error)

    lib = source('common', 'module common;\n' + providers.replace('record Text', 'export record Text').replace('record Bytes', 'export record Bytes') + '''
export def read(x:Text|Bytes,y:Text|Bytes):Int{return x.foo(y);}
export def compare(x:Text|Bytes,y:Text|Bytes):Bool{return x==y;}
export def generic[N:Int](x:Text|Bytes,y:Text|Bytes):Int{return x.foo(y)+N;}
''')
    client = source('client', '''import common as c;
print(c.read(c.Text(2),c.Text(3)));print(c.compare(c.Text(2),c.Bytes(2)));
print(c.generic[4](c.Bytes(2),c.Bytes(3)));
val x:c.Text|c.Bytes=c.Text(7);print(x.copy().size());
''')
    library_expected = '5\nfalse\n10\n7\n'
    run('--no-cache', client, '--root', root, output=library_expected)
    run('--no-cache', '--build-library', root / 'common.mlgb', 'common', '--root', root)
    public(root / 'common.mlgb', root / 'common-public.mlgb')
    lib.unlink()
    for suffix in ('', '-public'):
        args = ('--library', root / f'common{suffix}.mlgb', client)
        run(*args, env=env, output=library_expected)
        run(*args, env=env, output=library_expected)
    peer = source('peer', 'module peer;export record Pad{n:Int}export val greeting="padding";')
    run('--no-cache', '--build-library', root / 'peer.mlgb', 'peer', '--root', root)
    public(root / 'peer.mlgb', root / 'peer-public.mlgb')
    peer.unlink()
    broken = source('broken', 'import common as c;import peer as p;print(c.read(c.Text(1),c.Bytes(2)));')
    for order in (('peer', 'common'), ('common', 'peer')):
        args = [arg for name in order for arg in ('--library', root / f'{name}-public.mlgb')]
        run(*args, '--no-cache', client, output=library_expected)
        run(*args, '--no-cache', broken, error='Self argument has a different runtime member: foo')
print('union method tests passed')
