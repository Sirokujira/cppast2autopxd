#pragma once
// The members of an anonymous namespace are used as if they belonged to the
// enclosing one (#65).
namespace a {
namespace {
struct Inner { int v = 1; };
inline int hidden() { return 2; }
}
inline int shown(Inner i) { return i.v + 2; }
}
namespace {
inline int top() { return 4; }
}
