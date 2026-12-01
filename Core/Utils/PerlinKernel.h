#pragma once

#include <glm/gtc/noise.hpp>

#include <cstddef>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline float ComputePerlinValue(int x, int y)
    {
        return glm::perlin(glm::vec2(static_cast<float>(x) * 0.01, static_cast<float>(y) * 0.01));
    }

    inline std::vector<float> ComputePerlinRows(int resolution, int firstRow, int rowCount)
    {
        if (resolution <= 0 || firstRow < 0 || rowCount < 0 ||
            firstRow > resolution || rowCount > resolution - firstRow)
            throw std::invalid_argument("Invalid Perlin row range.");

        const size_t width = static_cast<size_t>(resolution);
        const size_t rows = static_cast<size_t>(rowCount);
        if (rows > std::vector<float>().max_size() / width)
            throw std::length_error("Perlin row range is too large.");

        std::vector<float> heights(rows * width);
        for (int localY = 0; localY < rowCount; ++localY)
        {
            const int y = firstRow + localY;
            for (int x = 0; x < resolution; ++x)
            {
                heights[static_cast<size_t>(localY) * width + x] =
                    ComputePerlinValue(x, y);
            }
        }

        return heights;
    }
}
