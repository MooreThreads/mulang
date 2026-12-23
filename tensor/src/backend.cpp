#include "mulang_tensor/backend.h"
#include "device.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <vector>
#ifdef MLG_TENSOR_HAS_CBLAS
#include <cblas.h>
#endif

namespace mulang_tensor { const MLGTensorCheckpointV1* checkpoint_api(); uint32_t inference_apply(const MLGTensorApplyRequest*, MLGTensorError*) noexcept; }

struct MLGTensorResult {
  MLGTensorResultInfo info{};
  std::vector<int64_t> dims, strides;
  std::vector<uint8_t> bytes;
  MLGTensorResult() { info.kind = MLG_TENSOR_UNIT; info.device = MLG_TENSOR_CPU; }
};

namespace {
using Shape = std::vector<int64_t>;
struct Unsupported : std::runtime_error { using std::runtime_error::runtime_error; };
void require(bool condition, const char* message) {
  if (!condition) throw std::invalid_argument(message);
}
size_t width(uint32_t dtype) {
  switch (dtype) {
    case MLG_TENSOR_F32: return 4;
    case MLG_TENSOR_F64: case MLG_TENSOR_I64: return 8;
    case MLG_TENSOR_BOOL: return 1;
    default: throw std::invalid_argument("Unsupported Tensor dtype");
  }
}
const char* dtype_name(uint32_t dtype) {
  static const char* names[] = {"F32", "F64", "I64", "BOOL"};
  (void)width(dtype); return names[dtype];
}
Shape shape(uint32_t rank, const int64_t* dims) {
  require(rank == 0 || dims, "Tensor shape pointer is null");
  return rank ? Shape(dims, dims + rank) : Shape{};
}
uint64_t elements(const Shape& dims) {
  bool empty = false;
  for (auto dim : dims) {
    require(dim >= 0, "Tensor dimensions must be nonnegative");
    if (dim == 0) empty = true;
  }
  if (empty) return 0;
  uint64_t count = 1;
  for (auto dim : dims) {
    require(count <= static_cast<uint64_t>(INT64_MAX) / static_cast<uint64_t>(dim), "Tensor element count overflow");
    count *= static_cast<uint64_t>(dim);
  }
  require(count <= SIZE_MAX, "Tensor element count overflow");
  return count;
}
Shape strides(const Shape& dims) {
  Shape result(dims.size()); int64_t step = 1;
  for (auto axis = dims.size(); axis > 0; --axis) {
    result[axis - 1] = step;
    require(dims[axis - 1] == 0 || step <= INT64_MAX / dims[axis - 1], "Tensor stride overflow");
    step *= dims[axis - 1];
  }
  return result;
}
uint64_t validate(const MLGTensorView& view) {
  const auto bytes = width(view.dtype);
  const auto count = elements(shape(view.rank, view.dims));
  require(view.rank == 0 || view.strides, "Tensor stride pointer is null");
  require(view.storage_elements <= SIZE_MAX / bytes, "Tensor byte size overflow");
  require(view.offset <= SIZE_MAX / bytes, "Tensor offset overflow");
  uint64_t last = view.offset;
  for (uint32_t axis = 0; axis < view.rank; ++axis) {
    require(view.strides[axis] >= 0, "Tensor negative strides are unsupported");
    if (!count || view.dims[axis] <= 1) continue;
    require(view.strides[axis] > 0, "Tensor broadcast strides are unsupported");
    const auto extent = static_cast<uint64_t>(view.dims[axis] - 1);
    const auto step = static_cast<uint64_t>(view.strides[axis]);
    require(extent <= (UINT64_MAX - last) / step, "Tensor stride overflow");
    last += extent * step;
  }
  if (count) {
    require(view.data, "Tensor data pointer is null");
    require(last < view.storage_elements, "Tensor view exceeds storage bounds");
  }
  return count;
}
void rank(const MLGTensorView& view, uint32_t expected) {
  require(view.rank == expected, "Tensor operation rank mismatch");
}
void floating(const MLGTensorView& view) {
  require(view.dtype == MLG_TENSOR_F32 || view.dtype == MLG_TENSOR_F64, "Tensor numeric operation requires F32 or F64");
}
void compatible(const MLGTensorView& left, const MLGTensorView& right, bool same_shape = false) {
  require(left.dtype == right.dtype, "Tensor operation dtype mismatch");
  if (same_shape) require(shape(left.rank, left.dims) == shape(right.rank, right.dims), "Tensor operation shape mismatch");
}
size_t offset(const MLGTensorView& view, size_t linear) {
  if (view.rank == 1 && view.strides[0] == 1) return view.offset + linear;
  if (view.rank == 2 && view.strides[1] == 1 && view.strides[0] == view.dims[1]) return view.offset + linear;
  auto result = view.offset;
  for (auto axis = view.rank; axis > 0; --axis) {
    const auto dim = static_cast<size_t>(view.dims[axis - 1]);
    result += (linear % dim) * static_cast<size_t>(view.strides[axis - 1]);
    linear /= dim;
  }
  return static_cast<size_t>(result);
}
size_t indexed(const MLGTensorView& view, const MLGTensorRequest& request) {
  require(request.index_count == view.rank, "Tensor index count must equal rank");
  require(!request.index_count || request.indices, "Tensor index pointer is null");
  auto result = view.offset;
  for (uint32_t axis = 0; axis < view.rank; ++axis) {
    const auto index = request.indices[axis];
    if (index < 0 || index >= view.dims[axis]) {
      std::ostringstream message;
      message << "Tensor " << dtype_name(view.dtype) << " shape=[";
      for (uint32_t i = 0; i < view.rank; ++i) { if (i) message << ","; message << view.dims[i]; }
      message << "] index " << index << " out of bounds at axis " << axis;
      throw std::invalid_argument(message.str());
    }
    result += static_cast<uint64_t>(index) * static_cast<uint64_t>(view.strides[axis]);
  }
  return static_cast<size_t>(result);
}
template<class T> T read(const MLGTensorView& view, size_t at) {
  T value; std::memcpy(&value, static_cast<const uint8_t*>(view.data) + at * sizeof(T), sizeof(T)); return value;
}
template<class T> int64_t argmax(const MLGTensorView& view, size_t count) {
  size_t best = 0; auto maximum = read<T>(view, offset(view, 0));
  for (size_t i = 1; i < count; ++i) {
    const auto value = read<T>(view, offset(view, i));
    if (value > maximum || (std::isnan(value) && !std::isnan(maximum))) {
      best = i; maximum = value;
    }
  }
  return static_cast<int64_t>(best);
}
void write(const MLGTensorView& view, size_t at, double value) {
  auto* destination = static_cast<uint8_t*>(view.data);
  if (view.dtype == MLG_TENSOR_F64) std::memcpy(destination + at * 8, &value, 8);
  else { const auto single = static_cast<float>(value); std::memcpy(destination + at * 4, &single, 4); }
}
std::vector<double> numbers(const MLGTensorView& view) {
  floating(view);
  std::vector<double> result(elements(shape(view.rank, view.dims)));
  for (size_t i = 0; i < result.size(); ++i) {
    const auto at = offset(view, i);
    result[i] = view.dtype == MLG_TENSOR_F64 ? read<double>(view, at) : read<float>(view, at);
  }
  return result;
}
void allocate(MLGTensorResult& result, uint32_t dtype, Shape dims) {
  const auto count = elements(dims), bytes = width(dtype);
  require(count <= SIZE_MAX / bytes, "Tensor byte size overflow");
  result.info.kind = MLG_TENSOR_VALUE;
  result.info.tensor.dtype = dtype;
  result.info.tensor.storage_elements = count;
  result.dims = std::move(dims); result.strides = strides(result.dims);
  result.bytes.resize(static_cast<size_t>(count) * bytes);
}
MLGTensorView owned_view(MLGTensorResult& result) {
  auto view = result.info.tensor;
  view.rank = static_cast<uint32_t>(result.dims.size());
  view.dims = result.dims.data(); view.strides = result.strides.data(); view.data = result.bytes.data();
  return view;
}
void numeric_result(MLGTensorResult& result, uint32_t dtype, Shape dims, const std::vector<double>& values) {
  allocate(result, dtype, std::move(dims));
  const auto view = owned_view(result);
  require(view.storage_elements == values.size(), "Tensor result size mismatch");
  for (size_t i = 0; i < values.size(); ++i) write(view, i, values[i]);
}
void copy(MLGTensorResult& result, const MLGTensorView& view) {
  allocate(result, view.dtype, shape(view.rank, view.dims)); const auto bytes = width(view.dtype);
  for (size_t i = 0; i < result.info.tensor.storage_elements; ++i)
    std::memcpy(result.bytes.data() + i * bytes, static_cast<const uint8_t*>(view.data) + offset(view, i) * bytes, bytes);
}
bool contiguous(const MLGTensorView& view) {
  if (!elements(shape(view.rank, view.dims))) return true;
  int64_t step = 1;
  for (auto axis = view.rank; axis > 0; --axis) {
    if (view.dims[axis - 1] > 1 && view.strides[axis - 1] != step) return false;
    step *= view.dims[axis - 1];
  }
  return true;
}
void view_result(MLGTensorResult& result, const MLGTensorView& source, Shape dims, Shape steps, uint64_t start) {
  result.info.kind = MLG_TENSOR_VIEW;
  result.info.tensor = source; result.info.tensor.data = nullptr; result.info.tensor.offset = start;
  result.dims = std::move(dims); result.strides = std::move(steps);
}
void inputs(const MLGTensorRequest& request, uint32_t count) {
  require(request.input_count == count, "Tensor backend input count mismatch");
  for (uint32_t i = 0; i < count; ++i) (void)validate(request.inputs[i]);
}
bool overlaps(const MLGTensorView& left, const MLGTensorView& right) {
  const auto a = reinterpret_cast<uintptr_t>(left.data), b = reinterpret_cast<uintptr_t>(right.data);
  const auto as = left.storage_elements * width(left.dtype), bs = right.storage_elements * width(right.dtype);
  return as && bs && (a <= b ? b - a < as : a - b < bs);
}
struct Classification { std::vector<double> probabilities; double loss = 0; int64_t correct = 0; };
Classification classify(const MLGTensorView& view, const MLGTensorRequest& request, bool labels) {
  rank(view, 2);
  const auto rows = static_cast<size_t>(view.dims[0]), columns = static_cast<size_t>(view.dims[1]);
  require(columns && (!labels || rows), "Tensor classification needs nonempty rows and classes");
  if (labels) {
    require(request.index_count == rows, "Tensor label count mismatch");
    require(request.indices, "Tensor label pointer is null");
  }
  Classification output; const auto values = numbers(view); output.probabilities.resize(values.size());
  for (size_t row = 0; row < rows; ++row) {
    auto best = size_t{0}; const auto base = row * columns;
    for (size_t col = 0; col < columns; ++col) {
      require(std::isfinite(values[base + col]), "Tensor classification logits must be finite");
      if (values[base + col] > values[base + best]) best = col;
    }
    const auto maximum = values[base + best]; double total = 0;
    for (size_t col = 0; col < columns; ++col) {
      output.probabilities[base + col] = std::exp(values[base + col] - maximum);
      total += output.probabilities[base + col];
    }
    for (size_t col = 0; col < columns; ++col) output.probabilities[base + col] /= total;
    if (labels) {
      const auto label = request.indices[row];
      require(label >= 0 && static_cast<size_t>(label) < columns, "Tensor class label out of range");
      output.loss += std::log(total) - (values[base + label] - maximum);
      if (static_cast<size_t>(label) == best) ++output.correct;
    }
  }
  if (labels) output.loss /= static_cast<double>(rows);
  return output;
}

// All adjoint arithmetic stays in the independent numerical backend.
// a is the operand being differentiated, b the saved other input/output,
// c the upstream gradient. integers select the primal op and operand edge.
void vjp(const MLGTensorRequest& request, MLGTensorResult& result) {
  inputs(request, 3);
  const auto& a = request.inputs[0]; const auto& b = request.inputs[1]; const auto& c = request.inputs[2];
  floating(a); floating(b); floating(c);
  const auto op = request.integers[0], edge = request.integers[1];
  require(edge == 0 || edge == 1, "Tensor VJP invalid operand edge");
  const auto dims = shape(a.rank, a.dims), gdims = shape(c.rank, c.dims);
  const auto count = elements(dims); const auto gradient = numbers(c);
  std::vector<double> output(count, 0.0);
  if (op == MLG_TENSOR_CROSS_ENTROPY_TENSOR) {
    require(edge == 0 && c.dtype == MLG_TENSOR_F64 && c.rank == 0, "Tensor loss VJP requires scalar F64 seed");
    auto classification = classify(a, request, true);
    const auto rows = static_cast<size_t>(a.dims[0]), cols = static_cast<size_t>(a.dims[1]);
    output = std::move(classification.probabilities);
    for (size_t row = 0; row < rows; ++row) output[row * cols + request.indices[row]] -= 1.0;
    for (auto& value : output) value *= gradient[0] / static_cast<double>(rows);
  } else {
    compatible(a,c);
    switch (op) {
      case MLG_TENSOR_MATMUL: {
        rank(a,2); rank(b,2); rank(c,2); compatible(a,b);
        const auto other = numbers(b);
        const auto rows = static_cast<size_t>(c.dims[0]), cols = static_cast<size_t>(c.dims[1]);
        const auto inner = static_cast<size_t>(edge == 0 ? a.dims[1] : a.dims[0]);
        if (edge == 0) {
          require(a.dims[0] == c.dims[0] && b.dims[0] == a.dims[1] && b.dims[1] == c.dims[1], "Tensor matmul VJP shape mismatch");
          for (size_t row=0;row<rows;++row) for (size_t k=0;k<inner;++k)
            for (size_t col=0;col<cols;++col) output[row*inner+k] += gradient[row*cols+col]*other[k*cols+col];
        } else {
          require(a.dims[1] == c.dims[1] && b.dims[0] == c.dims[0] && b.dims[1] == a.dims[0], "Tensor matmul VJP shape mismatch");
          for (size_t row=0;row<rows;++row) for (size_t k=0;k<inner;++k)
            for (size_t col=0;col<cols;++col) output[k*cols+col] += other[row*inner+k]*gradient[row*cols+col];
        }
        break;
      }
      case MLG_TENSOR_ADD: case MLG_TENSOR_ADD_BIAS: {
        require(a.rank <= c.rank, "Tensor broadcast VJP rank mismatch");
        const auto shift = c.rank - a.rank; const auto steps = strides(dims);
        for (size_t axis=0;axis<a.rank;++axis) require(a.dims[axis] == 1 || a.dims[axis] == c.dims[shift+axis], "Tensor broadcast VJP shape mismatch");
        for (size_t i=0;i<gradient.size();++i) {
          size_t at=0, linear=i;
          for (size_t axis=c.rank;axis>0;--axis) {
            const auto coordinate=linear % c.dims[axis-1]; linear /= c.dims[axis-1];
            if (axis>shift && a.dims[axis-shift-1]!=1) at += coordinate*steps[axis-shift-1];
          }
          output[at] += gradient[i];
        }
        break;
      }
      case MLG_TENSOR_SIGMOID: case MLG_TENSOR_SOFTMAX: {
        require(dims == gdims && dims == shape(b.rank,b.dims), "Tensor activation VJP shape mismatch"); compatible(a,b);
        const auto saved = numbers(b);
        if (op == MLG_TENSOR_SIGMOID) {
          for (size_t i=0;i<count;++i) output[i]=gradient[i]*saved[i]*(1.0-saved[i]);
        } else {
          rank(a,2); const auto cols=static_cast<size_t>(a.dims[1]); require(cols>0,"Tensor softmax VJP needs classes");
          for (size_t row=0;row<static_cast<size_t>(a.dims[0]);++row) {
            double dot=0; for (size_t col=0;col<cols;++col) dot += gradient[row*cols+col]*saved[row*cols+col];
            for (size_t col=0;col<cols;++col) output[row*cols+col]=saved[row*cols+col]*(gradient[row*cols+col]-dot);
          }
        }
        break;
      }
      case MLG_TENSOR_SUM: case MLG_TENSOR_MEAN: {
        rank(c,0); require(op == MLG_TENSOR_SUM || count>0,"Tensor mean needs nonempty input");
        const double seed=gradient[0]/(op == MLG_TENSOR_MEAN ? static_cast<double>(count) : 1.0);
        std::fill(output.begin(),output.end(),seed); break;
      }
      case MLG_TENSOR_SUM_ROWS: {
        rank(a,2); rank(c,1); require(a.dims[1]==c.dims[0],"Tensor sum_rows VJP shape mismatch");
        for (size_t i=0;i<count;++i) output[i]=gradient[i%gradient.size()];
        break;
      }
      case MLG_TENSOR_TRANSPOSE: {
        auto reversed=dims; std::reverse(reversed.begin(),reversed.end()); require(reversed==gdims,"Tensor transpose VJP shape mismatch");
        const auto steps=strides(dims);
        for (size_t i=0;i<gradient.size();++i) {
          size_t linear=i,at=0;
          for (size_t axis=c.rank;axis>0;--axis) { at += (linear % c.dims[axis-1])*steps[c.rank-axis]; linear /= c.dims[axis-1]; }
          output[at]=gradient[i];
        }
        break;
      }
      case MLG_TENSOR_COPY: case MLG_TENSOR_RESHAPE: case MLG_TENSOR_ASSERT_SHAPE:
        require(count==gradient.size(),"Tensor view VJP size mismatch"); output=gradient; break;
      case MLG_TENSOR_SLICE_ROWS: case MLG_TENSOR_GATHER_ROWS: {
        rank(a,2); rank(c,2); require(a.dims[1]==c.dims[1],"Tensor row VJP shape mismatch");
        const auto rows=static_cast<size_t>(c.dims[0]),cols=static_cast<size_t>(c.dims[1]);
        require(!request.index_count || request.indices,"Tensor row VJP indices are null");
        if (op==MLG_TENSOR_SLICE_ROWS) require(request.index_count==2 && request.indices[0]>=0 && request.indices[1]==c.dims[0] && request.indices[0]<=a.dims[0] && c.dims[0]<=a.dims[0]-request.indices[0],"Tensor slice VJP bounds mismatch");
        else require(request.index_count==rows,"Tensor gather VJP index count mismatch");
        for (size_t row=0;row<rows;++row) {
          const auto at=op==MLG_TENSOR_SLICE_ROWS ? request.indices[0]+static_cast<int64_t>(row) : request.indices[row];
          require(at>=0 && at<a.dims[0],"Tensor row VJP index out of bounds");
          for (size_t col=0;col<cols;++col) output[at*cols+col]+=gradient[row*cols+col];
        }
        break;
      }
      default: throw Unsupported("Tensor operation has no VJP rule");
    }
  }
  numeric_result(result,a.dtype,dims,output);
}

void run(const MLGTensorRequest& request, MLGTensorResult& result) {
  const auto& a = request.inputs[0]; const auto& b = request.inputs[1]; const auto& c = request.inputs[2];
  const auto op = request.operation;
  if (op <= MLG_TENSOR_FROM_ARRAY) {
    inputs(request, op >= MLG_TENSOR_FULL ? 2 : 1);
    const auto count = elements(shape(a.rank, a.dims)), bytes = width(a.dtype);
    if (op >= MLG_TENSOR_FULL) {
      compatible(a, b);
      if (op == MLG_TENSOR_FULL) rank(b, 0);
      else require(validate(b) == count, "Tensor from_array element count mismatch");
    }
    // Stage aliased construction input before committing to the destination.
    MLGTensorResult snapshot;
    if (op >= MLG_TENSOR_FULL) copy(snapshot, b);
    for (size_t i = 0; i < count; ++i) {
      auto* out = static_cast<uint8_t*>(a.data) + offset(a, i) * bytes;
      if (op == MLG_TENSOR_ONES) {
        switch (a.dtype) {
          case MLG_TENSOR_F32: { const float one = 1; std::memcpy(out, &one, bytes); break; }
          case MLG_TENSOR_F64: { const double one = 1; std::memcpy(out, &one, bytes); break; }
          case MLG_TENSOR_I64: { const int64_t one = 1; std::memcpy(out, &one, bytes); break; }
          case MLG_TENSOR_BOOL: *out = 1; break;
        }
      } else if (op >= MLG_TENSOR_FULL) {
        const auto at = op == MLG_TENSOR_FULL ? 0 : i;
        std::memcpy(out, snapshot.bytes.data() + at * bytes, bytes);
      } else std::memset(out, 0, bytes);
    }
    return;
  }
  switch (op) {
    case MLG_TENSOR_VJP: vjp(request,result); return;
    case MLG_TENSOR_SUM: case MLG_TENSOR_MEAN: {
      inputs(request,1); const auto values=numbers(a);
      require(op==MLG_TENSOR_SUM || !values.empty(),"Tensor mean needs nonempty input");
      double sum=0; for (auto value:values) sum+=value;
      if (op==MLG_TENSOR_MEAN) sum/=static_cast<double>(values.size());
      numeric_result(result,a.dtype,{}, {sum}); return;
    }
    case MLG_TENSOR_CROSS_ENTROPY_TENSOR: {
      inputs(request,1); const auto classification=classify(a,request,true);
      numeric_result(result,MLG_TENSOR_F64,{}, {classification.loss}); return;
    }
    case MLG_TENSOR_ARGMAX: {
      inputs(request, 1);
      require(a.dtype != MLG_TENSOR_BOOL, "Tensor argmax requires F32, F64 or I64");
      const auto count = elements(shape(a.rank, a.dims));
      require(count > 0, "Tensor argmax requires a nonempty Tensor");
      result.info.kind = MLG_TENSOR_INTEGER;
      switch (a.dtype) {
        case MLG_TENSOR_F32: result.info.integer = argmax<float>(a, count); break;
        case MLG_TENSOR_F64: result.info.integer = argmax<double>(a, count); break;
        case MLG_TENSOR_I64: result.info.integer = argmax<int64_t>(a, count); break;
      }
      return;
    }
    case MLG_TENSOR_ADD: {
      inputs(request, 2); compatible(a, b);
      require(a.dtype != MLG_TENSOR_BOOL, "Tensor addition requires F32, F64 or I64");
      const auto output_rank = std::max(a.rank, b.rank);
      Shape dims(output_rank);
      for (uint32_t axis = 0; axis < output_rank; ++axis) {
        const auto x = axis < output_rank - a.rank ? 1 : a.dims[axis - (output_rank - a.rank)];
        const auto y = axis < output_rank - b.rank ? 1 : b.dims[axis - (output_rank - b.rank)];
        require(x == y || x == 1 || y == 1, "Tensor addition broadcast dimension mismatch");
        dims[axis] = x == 1 ? y : x;
      }
      allocate(result, a.dtype, dims); const auto output = owned_view(result);
      auto broadcast_offset = [&](const MLGTensorView& input, size_t linear) {
        auto at = input.offset;
        for (auto axis = output_rank; axis > 0; --axis) {
          const auto coordinate = linear % static_cast<size_t>(dims[axis - 1]);
          linear /= static_cast<size_t>(dims[axis - 1]);
          if (axis > output_rank - input.rank) {
            const auto inner = axis - 1 - (output_rank - input.rank);
            if (input.dims[inner] != 1) at += coordinate * input.strides[inner];
          }
        }
        return static_cast<size_t>(at);
      };
      for (size_t i = 0; i < output.storage_elements; ++i) {
        const auto x = broadcast_offset(a, i), y = broadcast_offset(b, i);
        if (a.dtype == MLG_TENSOR_I64) {
          // Unsigned arithmetic gives defined two's-complement wraparound.
          const auto sum = read<uint64_t>(a, x) + read<uint64_t>(b, y);
          std::memcpy(result.bytes.data() + i * 8, &sum, 8);
        } else {
          const auto left = a.dtype == MLG_TENSOR_F64 ? read<double>(a, x) : read<float>(a, x);
          const auto right = b.dtype == MLG_TENSOR_F64 ? read<double>(b, y) : read<float>(b, y);
          write(output, i, left + right);
        }
      }
      return;
    }
    case MLG_TENSOR_RESHAPE: case MLG_TENSOR_ASSERT_SHAPE: {
      inputs(request, 1);
      require(a.dtype == request.output_dtype, "Tensor view cannot change dtype");
      const auto dims = shape(request.shape_rank, request.shape); const auto count = elements(dims);
      auto steps = strides(dims);
      if (op == MLG_TENSOR_ASSERT_SHAPE) {
        require(shape(a.rank, a.dims) == dims, "Tensor assert_shape mismatch");
        steps = a.rank ? Shape(a.strides, a.strides + a.rank) : Shape{};
      } else {
        require(elements(shape(a.rank, a.dims)) == count, "Tensor reshape element count mismatch");
        require(contiguous(a), "Tensor reshape requires contiguous storage; clone the view first");
      }
      view_result(result, a, dims, std::move(steps), a.offset); return;
    }
    case MLG_TENSOR_COPY: inputs(request, 1); copy(result, a); return;
    case MLG_TENSOR_TRANSPOSE: {
      inputs(request, 1); auto dims = shape(a.rank, a.dims);
      auto steps = a.rank ? Shape(a.strides, a.strides + a.rank) : Shape{};
      std::reverse(dims.begin(), dims.end()); std::reverse(steps.begin(), steps.end());
      view_result(result, a, std::move(dims), std::move(steps), a.offset); return;
    }
    case MLG_TENSOR_GET: case MLG_TENSOR_SET: {
      inputs(request, op == MLG_TENSOR_GET ? 1 : 2); const auto at = indexed(a, request);
      const auto bytes = width(a.dtype);
      if (op == MLG_TENSOR_GET) {
        allocate(result, a.dtype, {});
        std::memcpy(result.bytes.data(), static_cast<const uint8_t*>(a.data) + at * bytes, bytes);
      } else {
        rank(b, 0); compatible(a, b);
        std::memmove(static_cast<uint8_t*>(a.data) + at * bytes, static_cast<const uint8_t*>(b.data) + b.offset * bytes, bytes);
      }
      return;
    }
    case MLG_TENSOR_MATMUL: {
      inputs(request, 2); rank(a, 2); rank(b, 2); compatible(a, b); floating(a);
      require(a.dims[1] == b.dims[0], "Tensor matmul inner dimension mismatch");
      const Shape dims{a.dims[0], b.dims[1]};
      const auto m = static_cast<size_t>(a.dims[0]), k = static_cast<size_t>(a.dims[1]), n = static_cast<size_t>(b.dims[1]);
      if (mulang_tensor::gpu_candidate(request.device,request.device_index,m,n,k)) {
        MLGTensorResult packed_a,packed_b;
        const void* left=static_cast<const uint8_t*>(a.data)+a.offset*width(a.dtype);
        const void* right=static_cast<const uint8_t*>(b.data)+b.offset*width(b.dtype);
        if(!contiguous(a)){copy(packed_a,a);left=packed_a.bytes.data();}
        if(!contiguous(b)){copy(packed_b,b);right=packed_b.bytes.data();}
        allocate(result,a.dtype,dims);
        if(mulang_tensor::gpu_gemm(request.device,request.device_index,a.dtype,m,n,k,left,right,result.bytes.data())) {
          result.info.device=MLG_TENSOR_GPU;return;
        }
      }
#ifdef MLG_TENSOR_HAS_CBLAS
      // Preserve arbitrary-view semantics through the scalar fallback. Dense
      // and transposed matrices can go straight to CPU BLAS without boxing or
      // expanding an entire F32 weight matrix into Double temporaries.
      const auto dense = [](const MLGTensorView& v) { return v.strides[1]==1 && v.strides[0]>=std::max<int64_t>(v.dims[1],1); };
      const auto transposed = [](const MLGTensorView& v) { return v.strides[0]==1 && v.strides[1]>=std::max<int64_t>(v.dims[0],1); };
      const auto la=dense(a)?a.strides[0]:a.strides[1],lb=dense(b)?b.strides[0]:b.strides[1];
      if (m && k && n && m<=INT32_MAX && k<=INT32_MAX && n<=INT32_MAX && la<=INT32_MAX && lb<=INT32_MAX &&
          (dense(a)||transposed(a)) && (dense(b)||transposed(b))) {
        allocate(result,a.dtype,dims);
        const auto ta=dense(a)?CblasNoTrans:CblasTrans,tb=dense(b)?CblasNoTrans:CblasTrans;
        if(a.dtype==MLG_TENSOR_F32) cblas_sgemm(CblasRowMajor,ta,tb,m,n,k,1.0f,static_cast<const float*>(a.data)+a.offset,la,static_cast<const float*>(b.data)+b.offset,lb,0.0f,reinterpret_cast<float*>(result.bytes.data()),n);
        else cblas_dgemm(CblasRowMajor,ta,tb,m,n,k,1.0,static_cast<const double*>(a.data)+a.offset,la,static_cast<const double*>(b.data)+b.offset,lb,0.0,reinterpret_cast<double*>(result.bytes.data()),n);
        return;
      }
#endif
      std::vector<double> output(elements(dims), 0.0); const auto x = numbers(a), y = numbers(b);
      const bool finite_right = std::all_of(y.begin(), y.end(), [](double value) { return std::isfinite(value); });
      for (size_t row = 0; row < m && n > 0; ++row) for (size_t inner = 0; inner < k; ++inner) {
        const auto factor = x[row * k + inner];
        if (factor == 0.0 && finite_right) continue;
        auto* destination = output.data() + row * n; const auto* source = y.data() + inner * n;
        for (size_t col = 0; col < n; ++col) destination[col] += factor * source[col];
      }
      numeric_result(result, a.dtype, dims, output); return;
    }
    case MLG_TENSOR_ADD_BIAS: {
      inputs(request, 2); rank(a, 2); rank(b, 1); compatible(a, b);
      require(a.dims[1] == b.dims[0], "Tensor bias dimension mismatch");
      auto values = numbers(a); const auto bias = numbers(b);
      for (size_t i = 0; i < values.size(); ++i) values[i] += bias[i % bias.size()];
      numeric_result(result, a.dtype, shape(a.rank, a.dims), values); return;
    }
    case MLG_TENSOR_SIGMOID: case MLG_TENSOR_SIGMOID_BACKWARD: {
      inputs(request, op == MLG_TENSOR_SIGMOID ? 1 : 2);
      const auto values = numbers(a); auto output = values;
      if (op == MLG_TENSOR_SIGMOID_BACKWARD) {
        compatible(a, b, true); output = numbers(b);
        for (size_t i = 0; i < values.size(); ++i) output[i] *= values[i] * (1.0 - values[i]);
      } else for (auto& value : output) {
        if (value >= 0) value = 1.0 / (1.0 + std::exp(-value));
        else { const auto exponential = std::exp(value); value = exponential / (1.0 + exponential); }
      }
      numeric_result(result, a.dtype, shape(a.rank, a.dims), output); return;
    }
    case MLG_TENSOR_SUM_ROWS: {
      inputs(request, 1); rank(a, 2); const auto values = numbers(a);
      const Shape dims{a.dims[1]}; std::vector<double> output(elements(dims), 0.0);
      for (size_t i = 0; i < values.size(); ++i) output[i % output.size()] += values[i];
      numeric_result(result, a.dtype, dims, output); return;
    }
    case MLG_TENSOR_SOFTMAX: case MLG_TENSOR_CROSS_ENTROPY:
    case MLG_TENSOR_SOFTMAX_GRADIENT: case MLG_TENSOR_CORRECT_COUNT: {
      inputs(request, 1); auto output = classify(a, request, op != MLG_TENSOR_SOFTMAX);
      if (op == MLG_TENSOR_CROSS_ENTROPY) { result.info.kind = MLG_TENSOR_REAL; result.info.real = output.loss; }
      else if (op == MLG_TENSOR_CORRECT_COUNT) { result.info.kind = MLG_TENSOR_INTEGER; result.info.integer = output.correct; }
      else {
        if (op == MLG_TENSOR_SOFTMAX_GRADIENT) {
          const auto rows = static_cast<size_t>(a.dims[0]), columns = static_cast<size_t>(a.dims[1]);
          for (size_t row = 0; row < rows; ++row) output.probabilities[row * columns + request.indices[row]] -= 1.0;
          for (auto& value : output.probabilities) value /= static_cast<double>(rows);
        }
        numeric_result(result, a.dtype, shape(a.rank, a.dims), output.probabilities);
      }
      return;
    }
    case MLG_TENSOR_SGD_STEP: {
      inputs(request, 3); compatible(a, b, true); compatible(a, c, true); floating(a);
      require(!overlaps(a, b) && !overlaps(a, c) && !overlaps(b, c), "Tensor SGD buffers must have independent storage");
      const auto rate = request.reals[0], momentum = request.reals[1];
      require(std::isfinite(rate) && rate > 0 && std::isfinite(momentum) && momentum >= 0 && momentum < 1,
              "Tensor SGD requires positive finite rate and momentum in [0,1)");
      auto weights = numbers(a), velocity = numbers(c); const auto gradient = numbers(b);
      for (size_t i = 0; i < weights.size(); ++i) {
        velocity[i] = momentum * velocity[i] + gradient[i]; weights[i] -= rate * velocity[i];
        require(std::isfinite(velocity[i]) && std::isfinite(weights[i]), "Tensor SGD produced non-finite values");
        if (a.dtype == MLG_TENSOR_F32)
          require(std::isfinite(static_cast<float>(velocity[i])) && std::isfinite(static_cast<float>(weights[i])), "Tensor SGD F32 overflow");
      }
      for (size_t i = 0; i < weights.size(); ++i) { write(a, offset(a, i), weights[i]); write(c, offset(c, i), velocity[i]); }
      return;
    }
    case MLG_TENSOR_FILL_UNIFORM: case MLG_TENSOR_FILL_XAVIER_UNIFORM: {
      inputs(request, 1); floating(a);
      auto state = request.integers[0]; auto low = request.reals[0], high = request.reals[1];
      if (op == MLG_TENSOR_FILL_XAVIER_UNIFORM) {
        rank(a, 2);
        require(a.dims[0] > 0 && a.dims[1] > 0, "Tensor Xavier initialization needs positive fan dimensions");
        high = std::sqrt(6.0 / (static_cast<double>(a.dims[0]) + static_cast<double>(a.dims[1])));
        low = -high;
      }
      require(state > 0 && state < 2147483647 && std::isfinite(low) && std::isfinite(high) && low <= high && std::isfinite(high - low),
              "Tensor uniform initialization parameters invalid");
      if (a.dtype == MLG_TENSOR_F32)
        require(std::isfinite(static_cast<float>(low)) && std::isfinite(static_cast<float>(high)), "Tensor uniform F32 bounds overflow");
      const auto count = elements(shape(a.rank, a.dims));
      for (size_t i = 0; i < count; ++i) {
        state = state * 48271 % 2147483647;
        write(a, offset(a, i), low + (high - low) * (static_cast<double>(state) / 2147483647.0));
      }
      return;
    }
    case MLG_TENSOR_FILL_NORMAL: {
      inputs(request, 1); floating(a);
      auto state = request.integers[0];
      const auto mean = request.reals[0], deviation = request.reals[1];
      require(state > 0 && state < 2147483647 && std::isfinite(mean) && std::isfinite(deviation) && deviation >= 0,
              "Tensor normal initialization parameters invalid");
      if (a.dtype == MLG_TENSOR_F32)
        require(std::isfinite(static_cast<float>(mean)) && std::isfinite(static_cast<float>(deviation)),
                "Tensor normal F32 parameters overflow");
      const auto count = elements(shape(a.rank, a.dims));
      constexpr double kTwoPi = 6.283185307179586476925286766559;
      std::vector<double> staged(count);
      auto next = [&]() {
        state = state * 48271 % 2147483647;
        return static_cast<double>(state) / 2147483647.0;
      };
      for (size_t i = 0; i < count; i += 2) {
        const auto u1 = next(), u2 = next();
        const auto radius = std::sqrt(-2.0 * std::log(u1));
        const auto first = mean + deviation * radius * std::cos(kTwoPi * u2);
        require(std::isfinite(first), "Tensor normal value overflow");
        if (a.dtype == MLG_TENSOR_F32) require(std::isfinite(static_cast<float>(first)), "Tensor normal F32 value overflow");
        staged[i] = first;
        if (i + 1 < count) {
          const auto second = mean + deviation * radius * std::sin(kTwoPi * u2);
          require(std::isfinite(second), "Tensor normal value overflow");
          if (a.dtype == MLG_TENSOR_F32) require(std::isfinite(static_cast<float>(second)), "Tensor normal F32 value overflow");
          staged[i + 1] = second;
        }
      }
      for (size_t i = 0; i < count; ++i) write(a, offset(a, i), staged[i]);
      return;
    }
    case MLG_TENSOR_SLICE_ROWS: {
      inputs(request, 1); rank(a, 2); const auto start = request.integers[0], count = request.integers[1];
      require(start >= 0 && count >= 0 && start <= a.dims[0] && count <= a.dims[0] - start, "Tensor row slice out of range");
      require(!start || static_cast<uint64_t>(a.strides[0]) <= (UINT64_MAX - a.offset) / static_cast<uint64_t>(start), "Tensor offset overflow");
      view_result(result, a, {count, a.dims[1]}, Shape(a.strides, a.strides + 2), a.offset + start * static_cast<uint64_t>(a.strides[0]));
      return;
    }
    case MLG_TENSOR_GATHER_ROWS: {
      inputs(request, 1); rank(a, 2);
      require(request.index_count <= INT64_MAX, "Tensor gather size overflow");
      require(!request.index_count || request.indices, "Tensor index pointer is null");
      allocate(result, a.dtype, {static_cast<int64_t>(request.index_count), a.dims[1]}); const auto bytes = width(a.dtype);
      for (size_t row = 0; row < request.index_count; ++row) {
        const auto index = request.indices[row];
        require(index >= 0 && index < a.dims[0], "Tensor gather row out of range");
        for (int64_t col = 0; col < a.dims[1]; ++col) {
          const auto at = a.offset + index * static_cast<uint64_t>(a.strides[0]) + col * static_cast<uint64_t>(a.strides[1]);
          std::memcpy(result.bytes.data() + (row * a.dims[1] + col) * bytes, static_cast<const uint8_t*>(a.data) + at * bytes, bytes);
        }
      }
      return;
    }
    case MLG_TENSOR_SET_ROW: {
      inputs(request, 2); rank(a, 2); rank(b, 1); compatible(a, b); const auto row = request.integers[0];
      require(row >= 0 && row < a.dims[0], "Tensor set_row index out of range");
      require(b.dims[0] == a.dims[1], "Tensor set_row width mismatch");
      MLGTensorResult snapshot; copy(snapshot, b); const auto bytes = width(a.dtype);
      for (size_t col = 0; col < static_cast<size_t>(a.dims[1]); ++col) {
        const auto at = a.offset + row * static_cast<uint64_t>(a.strides[0]) + col * static_cast<uint64_t>(a.strides[1]);
        std::memcpy(static_cast<uint8_t*>(a.data) + at * bytes, snapshot.bytes.data() + col * bytes, bytes);
      }
      return;
    }
    default: throw Unsupported("Unsupported Tensor operation");
  }
}
template<class F> uint32_t protect(MLGTensorError* error, F function) noexcept {
  if (error) error->message[0] = 0;
  try { function(); return MLG_TENSOR_OK; }
  catch (const mulang_tensor::DeviceUnavailable& failure) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", failure.what()); return MLG_TENSOR_UNSUPPORTED; }
  catch (const Unsupported& failure) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", failure.what()); return MLG_TENSOR_UNSUPPORTED; }
  catch (const std::bad_alloc&) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", "Tensor backend allocation failed"); return MLG_TENSOR_NO_MEMORY; }
  catch (const std::invalid_argument& failure) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", failure.what()); return MLG_TENSOR_INVALID; }
  catch (const std::exception& failure) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", failure.what()); return MLG_TENSOR_INTERNAL; }
  catch (...) { if (error) std::snprintf(error->message, sizeof(error->message), "%s", "Unknown Tensor backend error"); return MLG_TENSOR_INTERNAL; }
}
uint32_t layout(uint32_t rank, const int64_t* dims, int64_t* steps, uint64_t* count, MLGTensorError* error) noexcept {
  return protect(error, [&] {
    require(count, "Tensor element output pointer is null");
    const auto dimensions = shape(rank, dims); const auto size = elements(dimensions);
    if (steps) { const auto values = strides(dimensions); std::copy(values.begin(), values.end(), steps); }
    *count = size;
  });
}
uint32_t execute(const MLGTensorRequest* request, MLGTensorResult** result, MLGTensorError* error) noexcept {
  if (result) *result = nullptr;
  return protect(error, [&] {
    require(request && result, "Tensor backend request/result pointer is null");
    require(request->struct_size >= sizeof(MLGTensorRequest), "Tensor backend request ABI size mismatch");
    mulang_tensor::validate_device(request->device,request->device_index,request->operation==MLG_TENSOR_MATMUL);
    auto output = std::make_unique<MLGTensorResult>(); run(*request, *output); *result = output.release();
  });
}
const MLGTensorResultInfo* result_info(const MLGTensorResult* result) noexcept {
  if (!result) return nullptr;
  // Metadata pointers are set before publication; readers never mutate results.
  return &result->info;
}
void release(MLGTensorResult* result) noexcept { delete result; }
uint32_t execute_published(const MLGTensorRequest* request, MLGTensorResult** result, MLGTensorError* error) noexcept {
  const auto status = execute(request, result, error);
  if (status == MLG_TENSOR_OK) {
    auto& output = **result;
    output.info.tensor.rank = static_cast<uint32_t>(output.dims.size());
    output.info.tensor.dims = output.dims.data(); output.info.tensor.strides = output.strides.data();
    if (output.info.kind == MLG_TENSOR_VALUE) output.info.tensor.data = output.bytes.data();
  }
  return status;
}
const MLGTensorBackendV1 backend{
  MLG_TENSOR_ABI_VERSION, sizeof(MLGTensorBackendV1), "mulang.host.cpu", MLG_TENSOR_CAP_HOST_CPU,
  layout, execute_published, result_info, release, mulang_tensor::checkpoint_api(), mulang_tensor::inference_apply, mulang_tensor::runtime_api(), mulang_tensor::packed_api(), mulang_tensor::resident_api()
};
}

extern "C" MLG_TENSOR_EXPORT const MLGTensorBackendV1* mulang_tensor_backend_v1(void) { return &backend; }
