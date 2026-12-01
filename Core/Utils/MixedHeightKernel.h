#pragma once

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline std::vector<float> MixHeightRows(
        const std::vector<float>& diamondSquareHeights,
        const std::vector<float>& voronoiHeights,
        int resolution,
        int firstRow,
        int rowCount,
        float diamondSquareWeight,
        float voronoiWeight)
    {
        if (resolution <= 0 || firstRow < 0 || rowCount < 0 ||
            firstRow > resolution || rowCount > resolution - firstRow ||
            !std::isfinite(diamondSquareWeight) || diamondSquareWeight < 0.0f ||
            diamondSquareWeight > 1.0f ||
            !std::isfinite(voronoiWeight) || voronoiWeight < 0.0f || voronoiWeight > 1.0f)
            throw std::invalid_argument("Invalid mixed heightmap dimensions or weights.");

        const std::size_t width = static_cast<std::size_t>(resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Mixed heightmap is too large.");
        const std::size_t heightCount = width * width;
        if (diamondSquareHeights.size() != heightCount ||
            voronoiHeights.size() != heightCount)
            throw std::invalid_argument("Invalid mixed heightmap dimensions or weights.");

        std::vector<float> mixed(static_cast<std::size_t>(rowCount) * width);
        for (int y = firstRow; y < firstRow + rowCount; ++y)
        {
            for (int x = 0; x < resolution; ++x)
            {
                const std::size_t index = static_cast<std::size_t>(y) * width + x;
                const std::size_t localIndex =
                    static_cast<std::size_t>(y - firstRow) * width + x;
                mixed[localIndex] = diamondSquareHeights[index] * diamondSquareWeight +
                    voronoiHeights[index] * voronoiWeight;
            }
        }
        return mixed;
    }
}
