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
    _Static_assert(size_##Name == sizeof(T), #T " size"); \
    _Static_assert(align_##Name == _Alignof(T), #T " alignment"); \
    _Static_assert(sign_##Name == (sign), #T " signedness")

CHECK(Int, int, Signed);
CHECK(Char, char, (char)-1 < 0 ? Signed : Unsigned);
CHECK(Float, float, None);
CHECK(Double, double, None);
#undef CHECK
_Static_assert(size_Void == 0 && align_Void == 0 && sign_Void == None, "void has no layout");
