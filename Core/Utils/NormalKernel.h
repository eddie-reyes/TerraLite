#pragma once

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline std::vector<float> ComputeNormalRows(
        const std::vector<float>& heights,
        int resolution,
        int firstRow,
        int rowCount,
        float sideLength)
    {
        if (resolution <= 0 || firstRow < 0 || rowCount < 0 ||
            firstRow > resolution || rowCount > resolution - firstRow ||
            !std::isfinite(sideLength) || sideLength <= 0.0f)
            throw std::invalid_argument("Invalid normal-map row range or grid spacing.");

        const size_t width = static_cast<size_t>(resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Normal-map heightfield is too large.");

        const size_t heightCount = width * width;
        if (heights.size() != heightCount)
            throw std::invalid_argument("Normal-map heightfield dimensions do not match.");
        if (heightCount > std::vector<float>().max_size() / 3)
            throw std::length_error("Normal map is too large.");

        const size_t normalCount = static_cast<size_t>(rowCount) * width * 3;
        std::vector<float> normals(normalCount);
        const int endRow = firstRow + rowCount;

        for (int y = firstRow; y < endRow; ++y)
        {
            for (int x = 0; x < resolution; ++x)
            {
                const size_t centerIndex = static_cast<size_t>(y) * width + x;
                const float centerHeight = heights[centerIndex];
                const float leftHeight = x > 0 ? heights[centerIndex - 1] : centerHeight;
                const float rightHeight = x < resolution - 1
                    ? heights[centerIndex + 1]
                    : centerHeight;
                const float upHeight = y > 0
                    ? heights[centerIndex - width]
                    : centerHeight;
                const float downHeight = y < resolution - 1
                    ? heights[centerIndex + width]
                    : centerHeight;

                const float dx = rightHeight - leftHeight;
                const float dy = downHeight - upHeight;
                const float inverseLength =
                    1.0f / std::sqrt(dx * dx + dy * dy + sideLength * sideLength);
                const size_t normalIndex =
                    (static_cast<size_t>(y - firstRow) * width + x) * 3;
                normals[normalIndex] = dx * inverseLength;
                normals[normalIndex + 1] = dy * inverseLength;
                normals[normalIndex + 2] = sideLength * inverseLength;
            }
        }

        return normals;
    }
}
