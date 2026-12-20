#include <stddef.h>
#include <stdint.h>

// 验证生成文件与目标 C 编译器一致，即使运行 TTC 的机器使用另一种 ABI。
enum {
    None, Signed, Unsigned,
#define TTC_TARGET_LAYOUT(bits, pointer_size, pointer_alignment) \
    bits_per_byte = bits, size_Ptr = pointer_size, align_Ptr = pointer_alignment,
#define TTC_TYPE_LAYOUT(Name, size, alignment, sign) \
    size_##Name = size, align_##Name = alignment, sign_##Name = sign,
#include "platform/target_layout.def"
#undef TTC_TYPE_LAYOUT
#undef TTC_TARGET_LAYOUT
};

_Static_assert(bits_per_byte == __CHAR_BIT__, "bits per byte");
_Static_assert(size_Ptr == sizeof(void *), "pointer size");
_Static_assert(align_Ptr == _Alignof(void *), "pointer alignment");

#define CHECK(Name, T, sign) \
    typedef T native_##Name; \
    _Static_assert(size_##Name == sizeof(T), #T " size"); \
    _Static_assert(align_##Name == _Alignof(T), #T " alignment"); \
    _Static_assert(sign_##Name == (sign), #T " signedness")

CHECK(Int, int, Signed);
CHECK(Char, char, (char)-1 < 0 ? Signed : Unsigned);
CHECK(Float, float, None);
CHECK(Double, double, None);
CHECK(SignedChar, signed char, Signed);
CHECK(UnsignedChar, unsigned char, Unsigned);
CHECK(Short, short, Signed);
CHECK(UnsignedShort, unsigned short, Unsigned);
CHECK(UnsignedInt, unsigned int, Unsigned);
CHECK(Long, long, Signed);
CHECK(UnsignedLong, unsigned long, Unsigned);
CHECK(LongLong, long long, Signed);
CHECK(UnsignedLongLong, unsigned long long, Unsigned);
#undef CHECK
_Static_assert(size_Void == 0 && align_Void == 0 && sign_Void == None, "void has no layout");

// 用指针类型比较，避免把同宽的两个不同整数类型误判为同一个类型。
#define TTC_TYPE_ALIAS(spelling, id, native) \
    _Static_assert(_Generic((spelling *)0, native_##native *: 1, default: 0), #spelling); \
    enum { has_##spelling = 1 };
#include "platform/target_alias.def"
#undef TTC_TYPE_ALIAS
_Static_assert(has_size_t && has_ptrdiff_t && has_wchar_t && has_intmax_t && has_uintmax_t,
               "missing standard C aliases");
#ifdef INT64_MAX
_Static_assert(has_int64_t, "missing int64_t");
#endif

#define ORDER_Little __ORDER_LITTLE_ENDIAN__
#define ORDER_Big __ORDER_BIG_ENDIAN__
#define ORDER_Pdp __ORDER_PDP_ENDIAN__
enum {
#define TTC_BYTE_ORDER(order) target_order = ORDER_##order,
#define TTC_TARGET_FEATURE(name, value) target_##name = value,
#include "platform/target_features.def"
#undef TTC_TARGET_FEATURE
#undef TTC_BYTE_ORDER
};
_Static_assert(target_order == __BYTE_ORDER__, "byte order");
_Static_assert(target_bits_per_byte == __CHAR_BIT__, "bits per byte");
_Static_assert(target_pointer_size == sizeof(void *), "pointer size");
_Static_assert(target_pointer_alignment == _Alignof(void *), "pointer alignment");
_Static_assert(target_pointer_bits == sizeof(void *) * __CHAR_BIT__, "pointer bits");
_Static_assert(target_max_fundamental_alignment == _Alignof(max_align_t), "fundamental alignment");
_Static_assert(target_biggest_alignment == __BIGGEST_ALIGNMENT__, "compiler alignment");
