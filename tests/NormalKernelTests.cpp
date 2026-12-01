#include "NormalKernel.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace
{
    bool NearlyEqual(float left, float right)
    {
        return std::fabs(left - right) <= 1e-6f;
    }

    bool CheckNormal(
        const std::vector<float>& normals,
        size_t vertex,
        float expectedX,
        float expectedY,
        float expectedZ)
    {
        const size_t index = vertex * 3;
        return NearlyEqual(normals[index], expectedX) &&
            NearlyEqual(normals[index + 1], expectedY) &&
            NearlyEqual(normals[index + 2], expectedZ);
    }
}

int main()
{
    constexpr int resolution = 5;
    constexpr float sideLength = 0.8f;

    const std::vector<float> flatHeights(resolution * resolution, 2.0f);
    const std::vector<float> flatNormals =
        Terrain::ComputeNormalRows(flatHeights, resolution, 0, resolution, sideLength);
    for (size_t vertex = 0; vertex < flatHeights.size(); ++vertex)
    {
        if (!CheckNormal(flatNormals, vertex, 0.0f, 0.0f, 1.0f))
        {
            std::cerr << "Flat heightfield should produce upward-facing normals.\n";
            return 1;
        }
    }

    std::vector<float> slopeHeights(resolution * resolution);
    for (int y = 0; y < resolution; ++y)
    {
        for (int x = 0; x < resolution; ++x)
            slopeHeights[static_cast<size_t>(y) * resolution + x] = x * 0.25f + y * 0.5f;
    }

    const std::vector<float> fullNormals =
        Terrain::ComputeNormalRows(slopeHeights, resolution, 0, resolution, sideLength);
    const float interiorLength = std::sqrt(0.5f * 0.5f + 1.0f + sideLength * sideLength);
    if (!CheckNormal(
            fullNormals,
            2 * resolution + 2,
            0.5f / interiorLength,
            1.0f / interiorLength,
            sideLength / interiorLength))
    {
        std::cerr << "Interior slope normal is incorrect.\n";
        return 1;
    }

    const float edgeLength = std::sqrt(0.25f * 0.25f + 0.5f * 0.5f + sideLength * sideLength);
    if (!CheckNormal(
            fullNormals,
            0,
            0.25f / edgeLength,
            0.5f / edgeLength,
            sideLength / edgeLength))
    {
        std::cerr << "Edge normal should use the center height for missing neighbors.\n";
        return 1;
    }

    std::vector<float> partitionedNormals;
    const int rowStarts[] = {0, 2, 2, 3};
    const int rowCounts[] = {2, 0, 1, 2};
    for (size_t partition = 0; partition < 4; ++partition)
    {
        const std::vector<float> rows = Terrain::ComputeNormalRows(
            slopeHeights,
            resolution,
            rowStarts[partition],
            rowCounts[partition],
            sideLength);
        partitionedNormals.insert(partitionedNormals.end(), rows.begin(), rows.end());
    }

    if (partitionedNormals != fullNormals)
    {
        std::cerr << "Concatenated row partitions differ from full-field normals.\n";
        return 1;
    }

    return 0;
}
