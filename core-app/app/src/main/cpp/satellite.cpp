// satellite.cpp — see satellite.hpp.
#include "satellite.hpp"
#include <stdexcept>
#ifdef __ANDROID__
#include <android/imagedecoder.h>
#endif

namespace iosmaps::core::satellite {
Image decode(const std::uint8_t* data, std::size_t size, [[maybe_unused]] bool keepAlpha) {
    Image out;
    if (size == 4) { out.empty = true; return out; }
    if (!data || size == 0) throw std::runtime_error("satellite: empty body");
#ifdef __ANDROID__
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromBuffer(data, size, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec)
        throw std::runtime_error("satellite: AImageDecoder cannot read the body");
    struct Del { AImageDecoder* d; ~Del() { AImageDecoder_delete(d); } } del{dec};
    if (AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888) != ANDROID_IMAGE_DECODER_SUCCESS)
        throw std::runtime_error("satellite: RGBA_8888 unsupported");
    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
    out.width = AImageDecoderHeaderInfo_getWidth(info);
    out.height = AImageDecoderHeaderInfo_getHeight(info);
    if (out.width <= 0 || out.height <= 0 || out.width > 4096 || out.height > 4096) throw std::runtime_error("satellite: bad image size");
    const std::size_t stride = AImageDecoder_getMinimumStride(dec);
    std::vector<std::uint8_t> px(stride * std::size_t(out.height));
    if (AImageDecoder_decodeImage(dec, px.data(), stride, px.size()) != ANDROID_IMAGE_DECODER_SUCCESS)
        throw std::runtime_error("satellite: decode failed");
    out.rgba.resize(std::size_t(out.width) * std::size_t(out.height) * 4);
    for (int y = 0; y < out.height; ++y)
        std::copy(px.begin() + std::ptrdiff_t(std::size_t(y) * stride), px.begin() + std::ptrdiff_t(std::size_t(y) * stride + std::size_t(out.width) * 4),
                  out.rgba.begin() + std::ptrdiff_t(std::size_t(y) * std::size_t(out.width) * 4));
    if (!keepAlpha) for (std::size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;   // opaque (iOS sets the alpha bit)
    return out;
#else
    throw std::runtime_error("satellite: image decoding needs Android");
#endif
}

int levelFor(std::uint32_t zooms, int z) {
    int best = -1, lowest = -1;
    for (int k = 0; k < 32; ++k) {
        if (!((zooms >> k) & 1u)) continue;
        if (lowest < 0) lowest = k;
        if (k <= z) best = k;
    }
    return best >= 0 ? best : lowest;
}
}  // namespace iosmaps::core::satellite
