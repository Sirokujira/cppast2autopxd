// Template parameters with defaults on functions (pcl/common/point_tests.h),
// and static members in front of ones that cannot be declared (VTK's
// vtkArrayReader.h).
#pragma once
#include <istream>
#include <type_traits>

namespace defaults
{
    // Only there to pick an overload: C++ fills it in.
    template <typename T, std::enable_if_t<std::is_integral<T>::value, bool> = true>
    bool whole(const T&) { return true; }
    template <typename T, typename = void> T same(T t) { return t; }
    template <typename T, typename Unused = int> T named(T t) { return t; }
    template <typename T, int N = 3> T times(T t) { return t * N; }
    template <int N = 3> int constant() { return N; }

    // The signature needs it, so it stays.
    template <typename T, typename U = T> U convert(const T& t) { return U(t); }

    class Reader
    {
    public:
        static int Read(std::istream&) { return 0; }
        int size() { return 7; }
        static int Load(std::istream&, int n) { return n; }
        static int count() { return 2; }
        template <typename T, typename = void> static T make(T t) { return t; }
        template <typename T, int N = 2> T scaled(T t) const { return t * N; }
    };
}
