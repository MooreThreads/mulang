#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MLG_EXT_ABI_VERSION 1u

struct MLGTensorView;

typedef enum {
  MLG_EXT_UNIT = 1,
  MLG_EXT_BOOL = 2,
  MLG_EXT_I64 = 3,
  MLG_EXT_F64 = 4,
  MLG_EXT_STRING = 5,
  MLG_EXT_TENSOR = 6,
  MLG_EXT_MUT_TENSOR = 7,
} MLGExtValueTag;

typedef struct {
  const char* data;
  uint32_t length;
} MLGExtStringView;

typedef struct {
  MLGExtValueTag tag;
  union {
    uint8_t boolean;
    int64_t i64;
    double f64;
    MLGExtStringView string;
    /* Host descriptor, borrowed until call returns. MLG_EXT_TENSOR is read-only;
     * MLG_EXT_MUT_TENSOR permits staged writes and bumps the storage version on
     * success. Neither may retain pointers or return a Tensor. */
    const struct MLGTensorView* tensor;
  } as;
} MLGExtValue;

typedef struct {
  const char* message;
} MLGExtError;

typedef bool (*MLGExtCallFn)(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error);

typedef struct MLGExtFunctionDecl {
  const char* name;
  uint32_t arity;
  MLGExtValueTag return_tag;
  const MLGExtValueTag* param_tags;
  MLGExtCallFn call;
  const char* doc;
} MLGExtFunctionDecl;

typedef struct {
  uint32_t abi_version;
  const char* module_name;
  const MLGExtFunctionDecl* functions;
  uint32_t function_count;
} MLGExtModule;

#ifdef __cplusplus
extern "C" {
#endif

const MLGExtModule* mulang_ext_init_v1(void);

#ifdef __cplusplus
}
#endif
