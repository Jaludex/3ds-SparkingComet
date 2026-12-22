#ifndef SPARKING_PORT_COMPAT_H
#define SPARKING_PORT_COMPAT_H

/*
 * Forced compatibility header (-include include/compat/port_compat.h) for
 * imported BT3 combat-engine sources. Bridges PS2 LP64 `long` semantics and
 * strips matching-build inline asm macros without modifying upstream headers.
 */

#include <stdint.h>

#define PORT 1

/* Take over include/types.h using exact-width stdint.h types (PS2 `long` is 64-bit). */
#define TYPES_H
typedef int8_t   s8;
typedef uint8_t  u8;
typedef int16_t  s16;
typedef uint16_t u16;
typedef int32_t  s32;
typedef uint32_t u32;
typedef int64_t  s64;
typedef uint64_t u64;
typedef float    f32;

_Static_assert(sizeof(s64) == 8u && sizeof(u64) == 8u, "64-bit integer width mismatch");
#if defined(__3DS__) || defined(SPARKING_ILP32)
_Static_assert(sizeof(void *) == 4u, "ILP32 required for 32-bit relocated game structs");
#endif

/* Strip matching-decompilation assembly inclusion macros. */
#define INCLUDE_ASM_H
#define INCLUDE_ASM(FOLDER, NAME)
#define INCLUDE_RODATA(FOLDER, NAME)
#define RODATA_ALIGN16()
#define LIT4_WORD(NAME, HEX)
#define ASM_STUB_BEGIN() extern int asm_stub_begin_
#define ASM_STUB_END() extern int asm_stub_end_

#endif /* SPARKING_PORT_COMPAT_H */
