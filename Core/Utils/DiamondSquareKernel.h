#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    inline uint64_t MixDiamondSquareKey(uint64_t value)
    {
        value += 0x9e3779b97f4a7c15ULL;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    }

    inline float DiamondSquareRandomSigned(uint64_t seed, int stage, int x, int y, uint64_t phase)
    {
        uint64_t key = MixDiamondSquareKey(seed);
        key = MixDiamondSquareKey(key ^ static_cast<uint64_t>(stage));
        key = MixDiamondSquareKey(key ^ (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) ^
                                  static_cast<uint32_t>(y));
        key = MixDiamondSquareKey(key ^ phase);

        const uint32_t sample = static_cast<uint32_t>(key >> 40);
        return static_cast<float>(sample) * (1.0f / 8388608.0f) - 1.0f;
    }

    inline size_t DiamondSquareHeightCount(int resolution)
    {
        if (resolution < 2)
            throw std::invalid_argument("Diamond-square resolution must be at least two.");

        const size_t width = static_cast<size_t>(resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Diamond-square heightmap is too large.");

        return width * width;
    }

    inline void ValidateDiamondSquareMap(const std::vector<float>& heights, int resolution)
    {
        const size_t count = DiamondSquareHeightCount(resolution);
        if (heights.size() != count)
            throw std::invalid_argument("Diamond-square heightmap dimensions do not match.");
    }

    inline void ValidateDiamondSquareRows(
        const std::vector<float>& heights,
        int resolution,
        int firstRow,
        int rowCount,
        int step,
        float amplitude,
        int stage)
    {
        ValidateDiamondSquareMap(heights, resolution);
        if (firstRow < 0 || rowCount < 0 || firstRow > resolution ||
            rowCount > resolution - firstRow || step <= 0 || stage < 0 ||
            !std::isfinite(amplitude) || amplitude < 0.0f)
            throw std::invalid_argument("Invalid diamond-square row range or parameters.");
    }

    inline float DiamondSquareAt(const std::vector<float>& heights, int resolution, int x, int y)
    {
        x = (x % resolution + resolution) % resolution;
        y = (y % resolution + resolution) % resolution;
        return heights[static_cast<size_t>(y) * resolution + x];
    }

    inline std::vector<float> InitializeDiamondSquareHeightMap(int resolution, uint64_t seed)
    {
        const size_t count = DiamondSquareHeightCount(resolution);
        std::vector<float> heights(count, 0.0f);

        heights[0] = 0.5f * DiamondSquareRandomSigned(seed, 0, 0, 0, 0);
        heights[static_cast<size_t>(resolution - 1)] =
            0.5f * DiamondSquareRandomSigned(seed, 0, resolution - 1, 0, 0);
        heights[static_cast<size_t>(resolution - 1) * resolution] =
            0.5f * DiamondSquareRandomSigned(seed, 0, 0, resolution - 1, 0);
        heights[static_cast<size_t>(resolution) * resolution - 1] =
            0.5f * DiamondSquareRandomSigned(seed, 0, resolution - 1, resolution - 1, 0);

        return heights;
    }

    inline void ApplyDiamondStepRows(
        std::vector<float>& heights,
        int resolution,
        int firstRow,
        int rowCount,
        int step,
        float amplitude,
        uint64_t seed,
        int stage)
    {
        ValidateDiamondSquareRows(heights, resolution, firstRow, rowCount, step, amplitude, stage);
        const int half = step / 2 == 0 ? 1 : step / 2;
        const int endRow = firstRow + rowCount;
        std::vector<float> phaseSnapshot;
        if (step == 1)
        {
            // At this final step, points in the same phase can read one another.
            phaseSnapshot = heights;
        }
        const std::vector<float>& source = step == 1 ? phaseSnapshot : heights;

        for (int y = half; y < resolution; y += step)
        {
            if (y < firstRow || y >= endRow)
                continue;

            for (int x = half; x < resolution; x += step)
            {
                const float a = DiamondSquareAt(source, resolution, x - half, y - half);
                const float b = DiamondSquareAt(source, resolution, x + half, y - half);
                const float c = DiamondSquareAt(source, resolution, x - half, y + half);
                const float d = DiamondSquareAt(source, resolution, x + half, y + half);
                const float average = 0.25f * (a + b + c + d);
                const float offset =
                    DiamondSquareRandomSigned(seed, stage, x, y, 1) * amplitude * average;
                heights[static_cast<size_t>(y) * resolution + x] = average + offset;
            }
        }
    }

    inline void ApplySquareStepRows(
        std::vector<float>& heights,
        int resolution,
        int firstRow,
        int rowCount,
        int step,
        float amplitude,
        uint64_t seed,
        int stage)
    {
        ValidateDiamondSquareRows(heights, resolution, firstRow, rowCount, step, amplitude, stage);
        const int half = step / 2 == 0 ? 1 : step / 2;
        const int endRow = firstRow + rowCount;
        std::vector<float> phaseSnapshot;
        if (step == 1)
        {
            phaseSnapshot = heights;
        }
        const std::vector<float>& source = step == 1 ? phaseSnapshot : heights;

        for (int y = 0; y < resolution; y += half)
        {
            if (y < firstRow || y >= endRow)
                continue;

            const int startX = ((y / half) % 2 == 0) ? half : 0;
            for (int x = startX; x < resolution; x += step)
            {
                const float a = DiamondSquareAt(source, resolution, x - half, y);
                const float b = DiamondSquareAt(source, resolution, x + half, y);
                const float c = DiamondSquareAt(source, resolution, x, y - half);
                const float d = DiamondSquareAt(source, resolution, x, y + half);
                const float average = 0.25f * (a + b + c + d);
                const float offset =
                    DiamondSquareRandomSigned(seed, stage, x, y, 2) * amplitude * average;
                heights[static_cast<size_t>(y) * resolution + x] = average + offset;
            }
        }
    }

    inline std::vector<float> GenerateDiamondSquareHeightMap(
        int resolution,
        float amplitude,
        float persistence,
        uint64_t seed)
    {
        if (!std::isfinite(amplitude) || amplitude < 0.0f ||
            !std::isfinite(persistence) || persistence < 0.0f)
            throw std::invalid_argument("Diamond-square amplitude and persistence must be finite and non-negative.");

        std::vector<float> heights = InitializeDiamondSquareHeightMap(resolution, seed);
        int step = resolution;
        int stage = 0;
        while (step >= 1)
        {
            ApplyDiamondStepRows(heights, resolution, 0, resolution, step, amplitude, seed, stage);
            ApplySquareStepRows(heights, resolution, 0, resolution, step, amplitude, seed, stage);
            amplitude *= persistence;
            step /= 2;
            ++stage;
        }

        return heights;
    }
}
