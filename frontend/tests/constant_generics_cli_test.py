"""P1-06: enum constants, integer expressions, packs and portable templates."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

compiler=Path(sys.argv[1]).resolve()
stdlib=Path(__file__).resolve().parents[2]/'stdlib'
def run(*args,error=None,env=None):
    result=subprocess.run([str(compiler),*map(str,args),'--root',str(stdlib)],text=True,capture_output=True,env=env,timeout=90)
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

with tempfile.TemporaryDirectory(prefix='mulang-constant-generics-') as directory:
    root=Path(directory)
    def source(name,text):
        path=root/(name+'.ms');path.write_text(text);return path
    library=source('constants','''module constants;
from std.tensor import DType,F32,F64,zeros;
export enum Mode=Fast|Slow;
export record Token[M:Mode] {value:Int}
export trait Read{def get(self:Self):Int;}
implement Read for Token[C:Mode]{def get(self:Self):Int{return self.value;}}
export def read(x:Read):Int{return x.get();}
export def choose[M:Mode]():Int {if(M==Fast){return 10;}return 20;}
export def name[M:Fast|Slow]():String {if(M!=Slow){return "fast";}return "slow";}
def add(a:Int,b:Int):Int{return a+b;}
export def sum[Shape:Int...]():Int{return add(Shape...);}
export def dimensions[Shape:Int...]():Array[Int]{return [Shape...];}
export def size[N:Int]():Int {return N;}
export def forward[N:Int]():Int {return size[N+1]();}
export def make[D:DType,Shape:Int...]():Tensor[D,Shape...] {return zeros[D,Shape...]();}
export def widen[N:Int](x:Tensor[F32,N]):Tensor[F32,N+1] {return zeros[F32,N+1]();}
export def floating[D:F32|F64]():Tensor[D,2] {return zeros[D,2]();}
export def shadow[N:Int]():Int {val N=99;return N;}
''')
    main=source('main','''import constants as c;from constants import Fast,Slow,Token;
from std.tensor import DType,F32,F64,I64,from_array;
print(c.choose[Fast]());print(c.choose[Slow]());print(c.name[Fast]());
print(Token[Fast](3).value);print(c.read(Token[Slow](4)));
print(c.size[2+3*4]());print(c.size[(2+3)*4]());print(c.size[-7/2]());print(c.size[7%3]());
print(c.sum[2,3]());print(c.dimensions[2,3]());print(c.dimensions[]());print(c.forward[3]());print(c.shadow[2]());
val x=c.make[F32,2,3]();print(x.dtype());print(x.shape());
print(c.make[I64]().shape());print(c.widen(from_array[F32,2]([1.0f,2.0f])).shape());
print(c.floating[F64]().dtype());val f=c.choose[Fast];print(f());
''')
    expected='10\n20\nfast\n3\n4\n14\n20\n-3\n1\n5\n[2, 3]\n[]\n4\n99\nF32\n[2, 3]\n[]\n[3]\nF64\n10\n'
    assert run('--no-cache',main,'--root',root)==expected
    run('--no-cache','--build-library',root/'constants.mlgb','constants','--root',root)
    public(root/'constants.mlgb',root/'constants-public.mlgb')
    library.unlink()
    env=dict(os.environ,MULANG_CACHE_DIR=str(root/'cache'))
    for suffix in ('','-public'):
        args=('--library',root/f'constants{suffix}.mlgb')
        assert run(*args,main,env=env)==expected
        assert run(*args,main,env=env)==expected
    other=source('other','module other;export enum Other=Fast|F32;')
    run('--no-cache','--build-library',root/'other.mlgb','other','--root',root)
    public(root/'other.mlgb',root/'other-public.mlgb')
    other.unlink()
    args=('--library',root/'constants-public.mlgb','--library',root/'other-public.mlgb')
    cases=[
      ('runtime_domain','enum E=A|B;val x:E=A();','not value types'),
      ('parameter_as_type','enum E=A|B;def wrong[C:E](x:C):Int{return 0;}','value type'),
      ('runtime_case','enum E=A|B;val x:A=A();','not value types'),
      ('constructor','enum E=A|B;val x=A();','compile-time only'),
      ('constant_value','enum E=A|B;print(A);','compile-time only'),
      ('array','enum E=A|B;var xs:Array[E];','not value types'),
      ('type_parameter','enum E=A|B;record Box[T]{value:Int}val b=Box[A](1);','type argument'),
      ('integer_kind','from std.tensor import F32;def size[N:Int]():Int{return N;}print(size[F32]());','Int dimension'),
      ('dtype_integer','import constants as c;print(c.make[1,2]().shape());','Enum constant'),
      ('foreign_dtype','import constants as c;from other import F32 as Wrong;var x:Tensor[Wrong,2];','dtype'),
      ('same_spelling','import constants as c;from other import Fast as Wrong;print(c.choose[Wrong]());','Enum constant'),
      ('domain_mismatch','import constants as c;enum Other=Different;print(c.choose[Different]());','Enum constant'),
      ('enum_shape','from std.tensor import F32,zeros;val x=zeros[F32,F32]();','Int'),
      ('integer_runtime','def size[N:Int]():Int{return N;}val n=2;print(size[n]());','generic argument'),
      ('zero','def size[N:Int]():Int{return N;}print(size[3/0]());','Division by zero'),
      ('overflow','def size[N:Int]():Int{return N;}print(size[9223372036854775807+1]());','overflow'),
      ('literal_range','def size[N:Int]():Int{return N;}print(size[9223372036854775808]());','out of range'),
      ('dynamic_value','from std.tensor import F32,zeros;def extent[N:Int](x:Tensor[F32,N]):Int{return N;}val x=zeros[F32,_]([2]);print(extent(x));','dynamic dimension'),
      ('effect','def size[N:Int]():Int{return N;}def effect():Int{return 2;}print(size[effect()]());','Generic type arguments'),
      ('pack_middle','def bad[Shape:Int...,N:Int]():Int{return 0;}','final generic parameter'),
      ('pack_kind','from std.tensor import F32;def bad[Shape:Int...]():Int{return 0;}print(bad[F32]());','Int'),
      ('subset','from std.tensor import BOOL;import constants as c;print(c.floating[BOOL]());','Enum constant'),
    ]
    for name,text,error in cases:
        run(*args,'--no-cache',source(name,text),error=error)
    # A new consumer instance after re-export is supplied by Core, not by old
    # compiled instances or source paths.
    run(*args,'--no-cache','--build-library',root/'merged.mlgb',main)
    public(root/'merged.mlgb',root/'merged-public.mlgb')
    later=source('later','import constants as c;print(c.forward[17]());')
    assert run('--library',root/'merged-public.mlgb','--no-cache',later)=='18\n'
print('constant generics tests passed')
