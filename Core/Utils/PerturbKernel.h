#pragma once

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline int WrapPerturbCoordinate(int coordinate, int resolution)
    {
        return (coordinate % resolution + resolution) % resolution;
    }

    inline float SamplePerturbHeight(
        const std::vector<float>& heights,
        int resolution,
        float x,
        float y)
    {
        const int x0 = static_cast<int>(std::floor(x));
        const int y0 = static_cast<int>(std::floor(y));
        const int x1 = x0 + 1;
        const int y1 = y0 + 1;
        const float alongX = x - static_cast<float>(x0);
        const float alongY = y - static_cast<float>(y0);
        const size_t width = static_cast<size_t>(resolution);

        const auto at = [&](int sampleX, int sampleY)
        {
            const size_t index =
                static_cast<size_t>(WrapPerturbCoordinate(sampleY, resolution)) * width +
                WrapPerturbCoordinate(sampleX, resolution);
            return heights[index];
        };

        const float bottom = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * alongX;
        const float top = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * alongX;
        return bottom + (top - bottom) * alongY;
    }

    inline std::vector<float> ComputePerturbedRows(
        const std::vector<float>& heights,
        const std::vector<float>& noiseX,
        const std::vector<float>& noiseY,
        int resolution,
        int firstRow,
        int rowCount,
        float maximumDisplacement)
    {
        if (resolution <= 0 || firstRow < 0 || rowCount < 0 ||
            firstRow > resolution || rowCount > resolution - firstRow ||
            !std::isfinite(maximumDisplacement) || maximumDisplacement < 0.0f ||
            maximumDisplacement > static_cast<float>(resolution))
            throw std::invalid_argument("Invalid perturbation row range or displacement.");

        const size_t width = static_cast<size_t>(resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Perturbation heightfield is too large.");

        const size_t heightCount = width * width;
        if (heights.size() != heightCount || noiseX.size() != heightCount ||
            noiseY.size() != heightCount)
            throw std::invalid_argument("Perturbation heightfield dimensions do not match.");

        std::vector<float> perturbed(static_cast<size_t>(rowCount) * width);
        for (int y = firstRow; y < firstRow + rowCount; ++y)
        {
            for (int x = 0; x < resolution; ++x)
            {
                const size_t index = static_cast<size_t>(y) * width + x;
                const float sourceX = static_cast<float>(x) +
                    noiseX[index] * maximumDisplacement;
                const float sourceY = static_cast<float>(y) +
                    noiseY[index] * maximumDisplacement;
                const size_t outputIndex =
                    static_cast<size_t>(y - firstRow) * width + x;
                perturbed[outputIndex] =
                    SamplePerturbHeight(heights, resolution, sourceX, sourceY);
            }
        }

        return perturbed;
    }
}
