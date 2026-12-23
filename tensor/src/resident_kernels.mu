#include "resident_kernels.hpp"
#include <musa_runtime.h>
#include <math.h>
using mulang_tensor::ResidentDeviceView;
namespace {
__global__ void probe_kernel(){}
__device__ uint64_t at(const ResidentDeviceView& v,uint64_t i){uint64_t p=v.offset;for(int a=int(v.rank)-1;a>=0;--a){p+=(i%v.dims[a])*v.strides[a];i/=v.dims[a];}return p;}
__global__ void copy_values(ResidentDeviceView src,ResidentDeviceView dst,uint64_t n){for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x)dst.data[at(dst,i)]=src.data[at(src,i)];}
__global__ void gather(ResidentDeviceView w,const int64_t* ids,float* dst,uint64_t n){const auto width=w.dims[1];for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x)dst[i]=w.data[ids[i/width]*width+i%width];}
__global__ void rope(ResidentDeviceView src,float* dst,int64_t start,float base,uint64_t n){
  const auto d=src.dims[2],h=src.dims[1],half=d/2;
  for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x){auto j=i%d,head=(i/d)%h,t=i/(d*h),pair=j%half;float inv=1.0f/powf(base,float(2*pair)/float(d));float angle=float(start+t)*inv,c=cosf(angle),s=sinf(angle);auto p=src.offset+t*src.strides[0]+head*src.strides[1]+pair*src.strides[2];float a=src.data[p],b=src.data[p+half*src.strides[2]];dst[i]=j<half?a*c-b*s:b*c+a*s;}
}
__global__ void pack_heads(ResidentDeviceView src,float* dst,int64_t heads,int64_t length){uint64_t d=src.dims[2],n=uint64_t(heads)*length*d;for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x){auto z=i%d,t=(i/d)%length,h=i/(d*length),group=h/(heads/src.dims[1]);dst[i]=src.data[src.offset+t*src.strides[0]+group*src.strides[1]+z*src.strides[2]];}}
__global__ void unpack_heads(const float* src,float* dst,int64_t tokens,int64_t heads,int64_t d){uint64_t n=uint64_t(tokens)*heads*d;for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x){auto z=i%d,h=(i/d)%heads,t=i/(d*heads);dst[i]=src[(h*tokens+t)*d+z];}}
__global__ void mask_values(float* dst,int64_t tokens,int64_t length,bool causal){uint64_t n=uint64_t(tokens)*length;for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=uint64_t(gridDim.x)*blockDim.x){auto t=i/length,k=i%length;dst[i]=causal&&k>length-tokens+t?-INFINITY:0.f;}}
__device__ bool better(float a,int64_t ia,float b,int64_t ib){if(isnan(a))return !isnan(b)||ia<ib;if(isnan(b))return false;return a>b||(a==b&&ia<ib);}
__global__ void reduce_first(ResidentDeviceView src,uint64_t n,float* values,int64_t* indices){
  __shared__ float scores[256];__shared__ int64_t ids[256];int lane=threadIdx.x;float best=-INFINITY;int64_t id=INT64_MAX;
  for(uint64_t i=uint64_t(blockIdx.x)*blockDim.x+lane;i<n;i+=uint64_t(gridDim.x)*blockDim.x){float x=src.data[at(src,i)];if(better(x,i,best,id)){best=x;id=i;}}
  scores[lane]=best;ids[lane]=id;__syncthreads();for(int stride=128;stride>0;stride/=2){if(lane<stride&&better(scores[lane+stride],ids[lane+stride],scores[lane],ids[lane])){scores[lane]=scores[lane+stride];ids[lane]=ids[lane+stride];}__syncthreads();}if(!lane){values[blockIdx.x]=scores[0];indices[blockIdx.x]=ids[0];}
}
__global__ void reduce_final(const float* values,const int64_t* indices,int n,int64_t* result){
  __shared__ float scores[256];__shared__ int64_t ids[256];int lane=threadIdx.x;float best=-INFINITY;int64_t id=INT64_MAX;
  for(int i=lane;i<n;i+=256)if(better(values[i],indices[i],best,id)){best=values[i];id=indices[i];}scores[lane]=best;ids[lane]=id;__syncthreads();for(int stride=128;stride>0;stride/=2){if(lane<stride&&better(scores[lane+stride],ids[lane+stride],scores[lane],ids[lane])){scores[lane]=scores[lane+stride];ids[lane]=ids[lane+stride];}__syncthreads();}if(!lane)*result=ids[0];
}
unsigned blocks(uint64_t n){return unsigned((n+255)/256>1024?1024:(n+255)/256);}
}
musaError_t mlg_resident_copy(musaStream_t s,ResidentDeviceView src,ResidentDeviceView dst,uint64_t n){if(n)copy_values<<<blocks(n),256,0,s>>>(src,dst,n);return musaGetLastError();}
musaError_t mlg_resident_gather(musaStream_t s,ResidentDeviceView w,const int64_t* ids,float* dst,uint64_t n){if(n)gather<<<blocks(n),256,0,s>>>(w,ids,dst,n);return musaGetLastError();}
musaError_t mlg_resident_rope(musaStream_t s,ResidentDeviceView src,float* dst,int64_t start,float base,uint64_t n){if(n)rope<<<blocks(n),256,0,s>>>(src,dst,start,base,n);return musaGetLastError();}
musaError_t mlg_resident_pack_heads(musaStream_t s,ResidentDeviceView src,float* dst,int64_t heads,int64_t length){uint64_t n=uint64_t(heads)*length*src.dims[2];if(n)pack_heads<<<blocks(n),256,0,s>>>(src,dst,heads,length);return musaGetLastError();}
musaError_t mlg_resident_unpack_heads(musaStream_t s,const float* src,float* dst,int64_t t,int64_t h,int64_t d){uint64_t n=uint64_t(t)*h*d;if(n)unpack_heads<<<blocks(n),256,0,s>>>(src,dst,t,h,d);return musaGetLastError();}
musaError_t mlg_resident_mask(musaStream_t s,float* dst,int64_t t,int64_t length,bool causal){uint64_t n=uint64_t(t)*length;if(n)mask_values<<<blocks(n),256,0,s>>>(dst,t,length,causal);return musaGetLastError();}
musaError_t mlg_resident_argmax(musaStream_t s,ResidentDeviceView src,uint64_t n,float* values,int64_t* indices,int64_t* result){auto b=blocks(n);reduce_first<<<b,256,0,s>>>(src,n,values,indices);auto status=musaGetLastError();if(status!=musaSuccess)return status;reduce_final<<<1,256,0,s>>>(values,indices,b,result);return musaGetLastError();}

musaError_t mlg_resident_probe(musaStream_t s){probe_kernel<<<1,1,0,s>>>();return musaGetLastError();}
