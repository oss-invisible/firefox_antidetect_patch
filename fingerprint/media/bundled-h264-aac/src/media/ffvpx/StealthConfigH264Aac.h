#if defined(__linux__) && !defined(__ANDROID__) && defined(__x86_64__)
// The H.264 and AAC decoders of ffvpx, built on Linux x86_64 only (not Android).
// Sources: FFmpeg n9.0.1 (README_MOZILLA), LGPL 2.1 or later (COPYING.LGPLv2.1), decoders and parsers only.
// Included from config_override.h, which is included after both config headers: no include guard.

#undef CONFIG_H264_DECODER
#define CONFIG_H264_DECODER 1
#undef CONFIG_AAC_DECODER
#define CONFIG_AAC_DECODER 1
#undef CONFIG_H264_PARSER
#define CONFIG_H264_PARSER 1
#undef CONFIG_AAC_PARSER
#define CONFIG_AAC_PARSER 1
#undef CONFIG_ADTS_HEADER
#define CONFIG_ADTS_HEADER 1
#undef CONFIG_ATSC_A53
#define CONFIG_ATSC_A53 1
#undef CONFIG_CABAC
#define CONFIG_CABAC 1
#undef CONFIG_DOVI_RPUDEC
#define CONFIG_DOVI_RPUDEC 1
#undef CONFIG_GOLOMB
#define CONFIG_GOLOMB 1
#undef CONFIG_H264CHROMA
#define CONFIG_H264CHROMA 1
#undef CONFIG_H264DSP
#define CONFIG_H264DSP 1
#undef CONFIG_H264PARSE
#define CONFIG_H264PARSE 1
#undef CONFIG_H264PRED
#define CONFIG_H264PRED 1
#undef CONFIG_H264QPEL
#define CONFIG_H264QPEL 1
#undef CONFIG_H264_SEI
#define CONFIG_H264_SEI 1
#undef CONFIG_ITUT_T35
#define CONFIG_ITUT_T35 1
#undef CONFIG_MPEG4AUDIO
#define CONFIG_MPEG4AUDIO 1
#undef CONFIG_SINEWIN
#define CONFIG_SINEWIN 1
#undef CONFIG_STARTCODE
#define CONFIG_STARTCODE 1
#undef CONFIG_VIDEODSP
#define CONFIG_VIDEODSP 1
#ifndef CONFIG_HEVC_SEI
#define CONFIG_HEVC_SEI 0
#endif
#ifndef CONFIG_VVC_SEI
#define CONFIG_VVC_SEI 0
#endif
#endif
