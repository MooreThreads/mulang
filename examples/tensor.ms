from std.tensor import DType,F32, from_array, reshape, assert_shape, sigmoid;

val matrix=from_array[F32,2,3]([1.0f,2.0f,3.0f,4.0f,5.0f,6.0f]);
print(matrix);
val transposed=matrix.transpose();
print(transposed.shape());
print(transposed.to_array());
transposed.set(2,1,42.0f);
print(matrix.get(1,2));

val independent=transposed.clone();
independent.set(2,1,7.0f);
print(matrix.get(1,2));
print(reshape[F32,6](independent).to_array());

val dynamic:Tensor[F32,_,_]=matrix;
val checked=assert_shape[F32,2,3](dynamic);
print(checked.get(1,2));

# Preserve both output dimensions through generic partial application and |>.
def dot[D:DType,M:Int,N:Int,K:Int](a:Tensor[D,M,K],b:Tensor[D,K,N]):Tensor[D,M,N] {
    return a.matmul(b);
}
val input=from_array[F32,3,1]([1.0f,0.0f,1.0f]);
val output:Tensor[F32,2,1]=input |> dot(matrix) |> sigmoid;
print(output.shape());
val layer=dot(matrix);
val result:Tensor[F32,2,1]=layer(input);
print(result.to_array());
