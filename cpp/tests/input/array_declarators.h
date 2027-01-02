// Arrays as parameters, and types written around an array's name: from
// PCL's poisson4/factor.h and VTK's vtkUniforms.h.
#pragma once

namespace arrays
{
    // Named like a Python keyword, in front of the dimensions.
    inline double angle(const double in[2]) { return in[0] + in[1]; }
    inline void scale(double in[2], double pass[2], const float from[1])
    {
        pass[0] = in[0] * from[0];
        pass[1] = in[1] * from[0];
    }

    // The const of the elements decides who may call it.
    inline double trace(const double m[2][2]) { return m[0][0] + m[1][1]; }
    inline int total(const int n, const int lambda[])
    {
        int sum = 0;
        for(int i = 0; i < n; ++i) sum += lambda[i];
        return sum;
    }
    inline const char* second(const char* const names[]) { return names[1]; }

    // Pointers and references to arrays.
    inline float rows(int count, const float (*v)[3])
    {
        return v[count - 1][2];
    }
    inline void clear(float (*in)[3], int count)
    {
        for(int i = 0; i < count; ++i) in[i][0] = in[i][1] = in[i][2] = 0;
    }
    inline double pair(const double (&p)[2]) { return p[0] - p[1]; }

    typedef float (*Row)[3];
    typedef const double Fixed[3];
    inline float corner(Row r) { return r[0][0]; }

    // Inside a function pointer's own parameters.
    typedef double (*Norm)(const double in[2], int);
    typedef float (*Pick)(const float (*v)[3], int);
    inline double apply(Norm f, const double v[2]) { return f(v, 2); }

    struct Uniforms
    {
        float last = 0;
        const int sizes[2] = {2, 3};
        float (*table)[3] = nullptr;
        void Set(const float (*v)[3], const float from[3])
        {
            last = v[0][1] + from[0];
        }
    };

    static double grid[2][2] = {{1, 2}, {3, 4}};
    static double (*rowsOfGrid)[2] = grid;
    static int (*hook)(int) = nullptr;
}
