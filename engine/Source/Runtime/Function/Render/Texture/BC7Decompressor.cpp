// =============================================================================
// BC7Decompressor.cpp
// -----------------------------------------------------------------------------
// BC7 is a block-compressed format: each 4x4 pixel block is 128 bits (16 bytes).
// Container parsing (DDS/DX10 header) lives in the caller; this file owns the
// block decoding and the padded-block -> tightly-packed RGBA8 output layout.
//
// The block decoder is bc7decomp (Richard Geldreich Jr., MIT / public domain,
// see the license block in bc7decomp.cpp). The previous hand-written decoder
// disagreed with the BC7 spec on endpoint component widths, p-bit placement and
// the mode 4/5 index selector, which made every block decode as noise.
// =============================================================================

#include "BC7Decompressor.h"
#include "bc7decomp.h"

#include "Runtime/Core/Base/Macro.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ZEngine::Render
{

// ---------------------------------------------------------------------------
// BC7Decompressor public API
// ---------------------------------------------------------------------------

bool BC7Decompressor::ValidateSize(uint32_t width, uint32_t height, size_t data_size)
{
    uint32_t blocks_x = (width + 3) / 4;
    uint32_t blocks_y = (height + 3) / 4;
    size_t expected = static_cast<size_t>(blocks_x) * blocks_y * 16;
    return data_size >= expected;
}

void BC7Decompressor::DecodeBlock(const uint8_t block[16], uint8_t out_pixels[64])
{
    bc7decomp::color_rgba pixels[16];
    if (!bc7decomp::unpack_bc7(block, pixels))
    {
        std::memset(out_pixels, 0, 64);
        return;
    }
    std::memcpy(out_pixels, pixels, 64);
}

BC7DecompressResult BC7Decompressor::Decompress(
    const uint8_t* compressed_data,
    size_t data_size,
    uint32_t width,
    uint32_t height)
{
    BC7DecompressResult result;

    if (width == 0 || height == 0)
    {
        result.error_message = "Invalid dimensions (0x0)";
        return result;
    }

    uint32_t blocks_x = (width + 3) / 4;
    uint32_t blocks_y = (height + 3) / 4;
    size_t expected_size = static_cast<size_t>(blocks_x) * blocks_y * 16;

    if (data_size < expected_size)
    {
        result.error_message = "Data size too small for given dimensions";
        return result;
    }

    // Output buffer: width * height * 4 (RGBA8), pad rows to 4-pixel boundary
    // for block decoding, then copy the actual width*height region.
    uint32_t padded_width = blocks_x * 4;
    uint32_t padded_height = blocks_y * 4;

    std::vector<uint8_t> padded_pixels(padded_width * padded_height * 4, 0);

    // Decode each block
    for (uint32_t by = 0; by < blocks_y; ++by)
    {
        for (uint32_t bx = 0; bx < blocks_x; ++bx)
        {
            const uint8_t* block_data = compressed_data + (by * blocks_x + bx) * 16;
            uint8_t block_pixels[64];
            DecodeBlock(block_data, block_pixels);

            // Copy 4x4 block into padded image
            for (int y = 0; y < 4; ++y)
            {
                for (int x = 0; x < 4; ++x)
                {
                    uint32_t px = bx * 4 + x;
                    uint32_t py = by * 4 + y;
                    if (px < padded_width && py < padded_height)
                    {
                        size_t dst = (py * padded_width + px) * 4;
                        size_t src = (y * 4 + x) * 4;
                        padded_pixels[dst + 0] = block_pixels[src + 0];
                        padded_pixels[dst + 1] = block_pixels[src + 1];
                        padded_pixels[dst + 2] = block_pixels[src + 2];
                        padded_pixels[dst + 3] = block_pixels[src + 3];
                    }
                }
            }
        }
    }

    // Trim to actual dimensions (remove padding)
    result.pixels.resize(static_cast<size_t>(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y)
    {
        std::memcpy(result.pixels.data() + y * width * 4,
                    padded_pixels.data() + y * padded_width * 4,
                    width * 4);
    }

    result.width = width;
    result.height = height;
    result.success = true;
    return result;
}

}  // namespace ZEngine::Render
