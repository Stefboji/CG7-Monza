#pragma once
// De Casteljau algorithm for evaluating Bezier curves.
// Reference: T. Grosch, "Computergrafik" - Vorlesungsfolien 10_Splines.pdf, slides 26-27.
//
// Implements the iterative de Casteljau scheme:
//
//   for (n = anz-2; n >= 0; n--)
//       for (i = 0; i <= n; i++)
//           P[i] = (1-t)*P[i] + t*P[i+1];
//   return P[0];
//
// Each step is a linear interpolation between adjacent control points.
// Repeating until a single point remains yields P(t).
//
// N = number of control points (2 = linear, 3 = quadratic, 4 = cubic, ...).
template <int N>
glm::vec3 EvaluateBezierDeCasteljau(const glm::vec3 (&controlPoints)[N], float t)
{
    // Work on a local copy; the algorithm overwrites it in place.
    glm::vec3 points[N];
    for (int i = 0; i < N; ++i)
        points[i] = controlPoints[i];

    for (int level = N - 1; level > 0; --level)
    {
        for (int i = 0; i < level; ++i)
        {
            points[i] = (1.0f - t) * points[i] + t * points[i + 1];
        }
    }

    return points[0];
}
