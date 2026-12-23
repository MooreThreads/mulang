#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MlAotRuntime MlAotRuntime;

MlAotRuntime* mlrt_create(void);
void mlrt_destroy(MlAotRuntime* runtime);

void* mlrt_make_int(MlAotRuntime* runtime, int64_t value);
void* mlrt_make_string(MlAotRuntime* runtime, const char* bytes, size_t length);
void mlrt_print(MlAotRuntime* runtime, void* value);

// Roots are stable slot addresses; the caller keeps them alive until pop.
void mlrt_root_push(MlAotRuntime* runtime, void** slot);
void mlrt_root_pop(MlAotRuntime* runtime);
void mlrt_collect(MlAotRuntime* runtime, int full);

const char* mlrt_last_error(void);

#ifdef __cplusplus
}
#endif
