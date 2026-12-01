#pragma once

#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

namespace Terrain
{
    struct ErosionTransfers
    {
        std::vector<float> amounts;
        std::vector<unsigned char> directions;
    };

    inline int WrapErosionCoordinate(int coordinate, int resolution)
    {
        return (coordinate % resolution + resolution) % resolution;
    }

    inline size_t ValidateErosionHeightMap(
        const std::vector<float>& heights,
        int resolution)
    {
        if (resolution <= 0)
            throw std::invalid_argument("Erosion resolution must be positive.");

        const size_t width = static_cast<size_t>(resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Erosion heightfield is too large.");

        const size_t heightCount = width * width;
        if (heights.size() != heightCount)
            throw std::invalid_argument("Erosion heightfield dimensions do not match.");

        return heightCount;
    }

    inline void ValidateErosionRows(
        int resolution,
        int firstRow,
        int rowCount,
        float talus,
        float strength)
    {
        if (firstRow < 0 || rowCount < 0 || firstRow > resolution ||
            rowCount > resolution - firstRow || !std::isfinite(talus) || talus < 0.0f ||
            !std::isfinite(strength) || strength < 0.0f || strength > 1.0f)
            throw std::invalid_argument("Invalid erosion row range or parameters.");
    }

    inline ErosionTransfers ComputeErosionTransfersRows(
        const std::vector<float>& heights,
        int resolution,
        int firstRow,
        int rowCount,
        float talus,
        float strength)
    {
        ValidateErosionHeightMap(heights, resolution);
        ValidateErosionRows(resolution, firstRow, rowCount, talus, strength);

        const size_t width = static_cast<size_t>(resolution);
        const size_t localCount = static_cast<size_t>(rowCount) * width;
        ErosionTransfers transfers{
            std::vector<float>(localCount, 0.0f),
            std::vector<unsigned char>(
                localCount, std::numeric_limits<unsigned char>::max())};

        constexpr int dx[] = {-1, 1, -1, 1};
        constexpr int dy[] = {-1, -1, 1, 1};
        for (int y = firstRow; y < firstRow + rowCount; ++y)
        {
            for (int x = 0; x < resolution; ++x)
            {
                const size_t index = static_cast<size_t>(y) * width + x;
                const float height = heights[index];
                float maximumDrop = 0.0f;
                int lowestDirection = -1;

                for (int direction = 0; direction < 4; ++direction)
                {
                    const int neighborX = WrapErosionCoordinate(x + dx[direction], resolution);
                    const int neighborY = WrapErosionCoordinate(y + dy[direction], resolution);
                    const size_t neighborIndex =
                        static_cast<size_t>(neighborY) * width + neighborX;
                    const float drop = height - heights[neighborIndex];
                    if (drop > maximumDrop)
                    {
                        maximumDrop = drop;
                        lowestDirection = direction;
                    }
                }

                if (maximumDrop > 0.0f && maximumDrop <= talus)
                {
                    const size_t localIndex =
                        static_cast<size_t>(y - firstRow) * width + x;
                    transfers.amounts[localIndex] = strength * maximumDrop;
                    transfers.directions[localIndex] =
                        static_cast<unsigned char>(lowestDirection);
                }
            }
        }

        return transfers;
    }

    inline std::vector<float> ApplyErosionRows(
        const std::vector<float>& heights,
        const std::vector<float>& transferAmounts,
        const std::vector<unsigned char>& transferDirections,
        int resolution,
        int firstRow,
        int rowCount)
    {
        const size_t heightCount = ValidateErosionHeightMap(heights, resolution);
        if (firstRow < 0 || rowCount < 0 || firstRow > resolution ||
            rowCount > resolution - firstRow ||
            transferAmounts.size() != heightCount ||
            transferDirections.size() != heightCount)
            throw std::invalid_argument("Invalid erosion result row range or transfer dimensions.");

        const size_t width = static_cast<size_t>(resolution);
        std::vector<float> eroded(static_cast<size_t>(rowCount) * width);
        constexpr int dx[] = {-1, 1, -1, 1};
        constexpr int dy[] = {-1, -1, 1, 1};
        const unsigned char noDirection = std::numeric_limits<unsigned char>::max();

        for (int y = firstRow; y < firstRow + rowCount; ++y)
        {
            for (int x = 0; x < resolution; ++x)
            {
                const size_t index = static_cast<size_t>(y) * width + x;
                float height = heights[index] - transferAmounts[index];
                for (int direction = 0; direction < 4; ++direction)
                {
                    const int sourceX =
                        WrapErosionCoordinate(x - dx[direction], resolution);
                    const int sourceY =
                        WrapErosionCoordinate(y - dy[direction], resolution);
                    const size_t sourceIndex =
                        static_cast<size_t>(sourceY) * width + sourceX;
                    if (transferDirections[sourceIndex] == direction &&
                        transferDirections[sourceIndex] != noDirection)
                        height += transferAmounts[sourceIndex];
                }

                const size_t localIndex =
                    static_cast<size_t>(y - firstRow) * width + x;
                eroded[localIndex] = height;
            }
        }

        return eroded;
    }
}
