#pragma once
namespace other {
struct Money { long cents; };
}
namespace shop {
template <typename T> struct Basket { T item; };
}
