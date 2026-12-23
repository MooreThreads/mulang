#pragma once
#include "resident_gpu.hpp"
#include <musa_runtime_api.h>
musaError_t mlg_resident_copy(musaStream_t, mulang_tensor::ResidentDeviceView,
                              mulang_tensor::ResidentDeviceView, uint64_t);
musaError_t mlg_resident_gather(musaStream_t, mulang_tensor::ResidentDeviceView,
                                const int64_t *, float *, uint64_t);
musaError_t mlg_resident_rope(musaStream_t, mulang_tensor::ResidentDeviceView,
                              float *, int64_t, float, uint64_t);
musaError_t mlg_resident_pack_heads(musaStream_t,
                                    mulang_tensor::ResidentDeviceView, float *,
                                    int64_t, int64_t);
musaError_t mlg_resident_unpack_heads(musaStream_t, const float *, float *,
                                      int64_t, int64_t, int64_t);
musaError_t mlg_resident_mask(musaStream_t, float *, int64_t, int64_t, bool);
musaError_t mlg_resident_argmax(musaStream_t, mulang_tensor::ResidentDeviceView,
                                uint64_t, float *, int64_t *, int64_t *);

musaError_t mlg_resident_probe(musaStream_t);
