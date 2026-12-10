#pragma once
#include <string>
#include <string_view>

namespace hyprcapture {
inline constexpr const char* sdrVideoFilter = "scale=in_range=full:out_range=tv:out_color_matrix=bt709,setparams=range=limited:color_primaries=bt709:color_trc=iec61966-2-1:colorspace=bt709";

// VA-API VP9 encoders leave the bitstream color space unknown, which decoders read as BT.601.
inline const char* sdrColorMatrix(std::string_view codec) {
    return codec == "vp9_vaapi" ? "smpte170m" : "bt709";
}

// Intel's iHD driver picks the conversion matrix from out_color_primaries and ignores out_color_matrix:
// without primaries it converts with BT.601, so BT.709 output names both.
inline std::string sdrVaapiFilter(std::string_view codec) {
    const std::string matrix = sdrColorMatrix(codec);
    return "format=rgba,hwupload,scale_vaapi=format=nv12:out_color_matrix=" + matrix + ":out_range=tv" +
        (matrix == "bt709" ? ":out_color_primaries=bt709" : "") +
        ",setparams=range=limited:color_primaries=bt709:color_trc=iec61966-2-1:colorspace=" + matrix;
}
}
