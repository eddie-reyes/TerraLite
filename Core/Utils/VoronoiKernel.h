#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline std::vector<float> GenerateVoronoiFeaturePoints(
        int resolution,
        int cellsPerAxis,
        int pointsPerCell,
        uint64_t seed)
    {
        if (resolution <= 0 || cellsPerAxis <= 0 || pointsPerCell <= 0)
            throw std::invalid_argument("Voronoi dimensions and point counts must be positive.");

        const size_t cells = static_cast<size_t>(cellsPerAxis);
        const size_t points = static_cast<size_t>(pointsPerCell);
        if (cells > std::vector<float>().max_size() / 2 / cells ||
            points > std::vector<float>().max_size() / 2 / (cells * cells))
            throw std::length_error("Voronoi feature count is too large.");

        const size_t featureCount = cells * cells * points;
        if (featureCount > std::vector<float>().max_size() / 2)
            throw std::length_error("Voronoi feature count is too large.");

        std::vector<float> features;
        features.reserve(featureCount * 2);

        const float regionSize = static_cast<float>(resolution) / static_cast<float>(cellsPerAxis);
        std::mt19937_64 engine(seed);
        std::uniform_real_distribution<float> jitter(-1.0f, 1.0f);

        for (int gy = 0; gy < cellsPerAxis; ++gy)
        {
            for (int gx = 0; gx < cellsPerAxis; ++gx)
            {
                for (int k = 0; k < pointsPerCell; ++k)
                {
                    features.push_back((gx + jitter(engine)) * regionSize);
                    features.push_back((gy + jitter(engine)) * regionSize);
                }
            }
        }

        return features;
    }

    inline std::vector<float> ComputeVoronoiRows(
        int resolution,
        const std::vector<float>& features,
        int firstRow,
        int rowCount)
    {
        if (resolution <= 0 || firstRow < 0 || rowCount < 0 ||
            firstRow > resolution || rowCount > resolution - firstRow ||
            features.size() < 4 || features.size() % 2 != 0)
            throw std::invalid_argument("Invalid Voronoi row range or feature points.");

        std::vector<float> heights(static_cast<size_t>(rowCount) * resolution);

        for (int localY = 0; localY < rowCount; ++localY)
        {
            const int y = firstRow + localY;
            for (int x = 0; x < resolution; ++x)
            {
                float nearest = std::numeric_limits<float>::max();
                float secondNearest = std::numeric_limits<float>::max();

                for (size_t i = 0; i < features.size(); i += 2)
                {
                    float dx = std::abs(static_cast<float>(x) - features[i]);
                    float dy = std::abs(static_cast<float>(y) - features[i + 1]);
                    dx = std::min(dx, static_cast<float>(resolution) - dx);
                    dy = std::min(dy, static_cast<float>(resolution) - dy);
                    const float distance = dx * dx + dy * dy;

                    if (distance < nearest)
                    {
                        secondNearest = nearest;
                        nearest = distance;
                    }
                    else if (distance < secondNearest)
                    {
                        secondNearest = distance;
                    }
                }

                heights[static_cast<size_t>(localY) * resolution + x] = nearest - secondNearest;
            }
        }

        return heights;
    }

    inline void NormalizeHeightMap(std::vector<float>& heights)
    {
        if (heights.empty())
            return;

        const auto [minimum, maximum] = std::minmax_element(heights.begin(), heights.end());
        const float minHeight = *minimum;
        const float range = *maximum - minHeight;
        if (range <= 1e-8f)
            return;

        for (float& height : heights)
            height = ((height - minHeight) / range) - 0.5f;
    }
}
