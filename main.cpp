// 视频转 PNG — 基于 ImGui + DirectX 11 的视频帧提取工具
// 使用 FFmpeg API (libavformat + libavcodec + libswscale) 进行视频解码和 PNG 编码

#ifndef NOMINMAX
#define NOMINMAX  // 在 windows.h 之前阻止 min/max 宏
#endif

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <d3d11.h>
#include <tchar.h>

#include <windows.h>
#include <shlobj.h>          // IFileOpenDialog
#include <shobjidl.h>        // IFileDialogEvents
#include <commdlg.h>         // GetOpenFileName (fallback)

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <filesystem>

extern "C" {
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
#include "libavutil/avutil.h"
#include "libavutil/imgutils.h"
#include "libswscale/swscale.h"
}

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "avformat.lib")
#pragma comment(lib, "avcodec.lib")
#pragma comment(lib, "avutil.lib")
#pragma comment(lib, "swscale.lib")

// ─── D3D11 / ImGui 全局状态 ───────────────────────────────────────────
static ID3D11Device*            g_pd3dDevice = nullptr;
static ID3D11DeviceContext*     g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*          g_pSwapChain = nullptr;
static bool                     g_SwapChainOccluded = false;
static UINT                     g_ResizeWidth = 0, g_ResizeHeight = 0;
static ID3D11RenderTargetView*  g_mainRenderTargetView = nullptr;

// ─── 应用状态 ─────────────────────────────────────────────────────────
static wchar_t  g_videoPath[MAX_PATH]   = L"";   // 输入视频路径
static wchar_t  g_outputDir[MAX_PATH]   = L"";   // 输出目录

enum class ExtractMode { ByCount = 0, ByTime, ByFrame };
static ExtractMode g_extractMode        = ExtractMode::ByCount;
static int      g_outputCount           = 10;     // 按数量模式
static int      g_outputCountMin        = 1;
static int      g_outputCountMax        = 1000;
static int      g_threadCount           = 1;       // 并行线程数 (1=单进程)
static int      g_threadCountMin        = 1;
static int      g_threadCountMax        = 16;
static double   g_extractIntervalSec    = 1.0;    // 按时间间隔(秒)
static int      g_extractFrameStep      = 10;     // 按帧间隔
static int      g_estimatedOutputCount  = 0;      // 预计输出数量

// 视频信息
static double   g_videoDuration         = 0.0;    // 秒
static int      g_videoWidth            = 0;
static int      g_videoHeight           = 0;
static double   g_videoFPS              = 0.0;
static int64_t  g_videoTotalFrames      = 0;
static bool     g_videoInfoLoaded       = false;
static bool     g_videoInfoLoading      = false;
static std::string g_videoInfoError;

// 转换状态
static bool     g_converting            = false;
static bool     g_conversionDone        = false;
static bool     g_conversionError       = false;
static float    g_progress              = 0.0f;
static std::string g_statusText;
static std::string g_conversionErrorMsg;
static int      g_actualOutputCount     = 0;

// 后台线程
static std::thread              g_conversionThread;
static std::atomic<bool>        g_threadCancelled{ false };
static std::atomic<float>       g_threadProgress{ 0.0f };
static std::atomic<bool>        g_threadDone{ false };
static std::atomic<bool>        g_threadError{ false };
static std::string              g_threadErrorMsg;

// ─── 前向声明 ─────────────────────────────────────────────────────────
bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ─── 辅助: 窄字符串 ↔ 宽字符串 ───────────────────────────────────────
static std::string WToStr(const wchar_t* w) {
    if (!w || !*w) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string result(len - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, result.data(), len, nullptr, nullptr);
    return result;
}

static std::wstring StrToW(const char* s) {
    if (!s || !*s) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (len <= 0) return {};
    std::wstring result(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, result.data(), len);
    return result;
}

// ─── FFmpeg API 获取视频信息 ─────────────────────────────────────────
static void LoadVideoInfo() {
    g_videoInfoLoaded = false;
    g_videoInfoLoading = true;
    g_videoInfoError.clear();
    g_videoDuration = 0;
    g_videoWidth = g_videoHeight = 0;
    g_videoFPS = 0;
    g_videoTotalFrames = 0;

    std::string pathUtf8 = WToStr(g_videoPath);
    if (pathUtf8.empty()) {
        g_videoInfoError = "视频路径为空。";
        g_videoInfoLoading = false;
        return;
    }

    AVFormatContext* fmt_ctx = nullptr;
    if (avformat_open_input(&fmt_ctx, pathUtf8.c_str(), nullptr, nullptr) < 0) {
        g_videoInfoError = "无法打开视频文件 (avformat_open_input 失败)。";
        g_videoInfoLoading = false;
        return;
    }

    if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
        avformat_close_input(&fmt_ctx);
        g_videoInfoError = "无法获取视频流信息。";
        g_videoInfoLoading = false;
        return;
    }

    int video_stream_idx = -1;
    for (unsigned i = 0; i < fmt_ctx->nb_streams; i++) {
        if (fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            video_stream_idx = (int)i;
            break;
        }
    }

    if (video_stream_idx == -1) {
        avformat_close_input(&fmt_ctx);
        g_videoInfoError = "未找到视频流。";
        g_videoInfoLoading = false;
        return;
    }

    AVStream* st = fmt_ctx->streams[video_stream_idx];
    AVCodecParameters* par = st->codecpar;

    g_videoWidth = par->width;
    g_videoHeight = par->height;
    g_videoDuration = fmt_ctx->duration > 0 ? fmt_ctx->duration / (double)AV_TIME_BASE : 0.0;
    if (g_videoDuration <= 0 && st->duration > 0) {
        g_videoDuration = st->duration * av_q2d(st->time_base);
    }

    g_videoFPS = av_q2d(st->avg_frame_rate);
    if (g_videoFPS <= 0.0) {
        g_videoFPS = av_q2d(st->r_frame_rate);
    }

    g_videoTotalFrames = st->nb_frames;
    if (g_videoTotalFrames <= 0 && g_videoDuration > 0.0 && g_videoFPS > 0.0) {
        g_videoTotalFrames = (int64_t)(g_videoDuration * g_videoFPS);
    }

    avformat_close_input(&fmt_ctx);

    if (g_videoWidth <= 0 || g_videoHeight <= 0) {
        g_videoInfoError = "无法解析有效的视频分辨率。";
        g_videoInfoLoading = false;
        return;
    }

    if (g_videoTotalFrames > 0) {
        g_outputCountMax = (int)g_videoTotalFrames;
    } else {
        g_outputCountMax = 1000;
    }
    if (g_outputCount > g_outputCountMax) g_outputCount = g_outputCountMax;
    if (g_outputCount < 1) g_outputCount = 1;

    g_videoInfoLoaded = true;
    g_videoInfoLoading = false;
}

// ─── 重新计算预计输出数量 ────────────────────────────────────────────
static void RecalcEstimatedCount() {
    if (!g_videoInfoLoaded) {
        g_estimatedOutputCount = 0;
        return;
    }
    switch (g_extractMode) {
    case ExtractMode::ByCount:
        g_estimatedOutputCount = g_outputCount;
        break;
    case ExtractMode::ByTime:
        if (g_videoDuration > 0.0 && g_extractIntervalSec > 0.0) {
            g_estimatedOutputCount = (int)(g_videoDuration / g_extractIntervalSec) + 1;
            if (g_estimatedOutputCount > 10000) g_estimatedOutputCount = 10000;
        } else {
            g_estimatedOutputCount = 0;
        }
        break;
    case ExtractMode::ByFrame:
        if (g_videoTotalFrames > 0 && g_extractFrameStep > 0) {
            g_estimatedOutputCount = (int)(g_videoTotalFrames / g_extractFrameStep);
        } else if (g_videoDuration > 0.0 && g_videoFPS > 0.0 && g_extractFrameStep > 0) {
            int64_t estFrames = (int64_t)(g_videoDuration * g_videoFPS);
            g_estimatedOutputCount = (int)(estFrames / g_extractFrameStep);
        } else {
            g_estimatedOutputCount = 0;
        }
        break;
    }
    if (g_estimatedOutputCount < 0) g_estimatedOutputCount = 0;
}

// ─── 保存单帧为 PNG ──────────────────────────────────────────────────
static bool SaveFrameAsPNG(AVFrame* rgbFrame, const std::wstring& filename) {
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!codec) return false;

    AVCodecContext* enc = avcodec_alloc_context3(codec);
    if (!enc) return false;

    enc->width = rgbFrame->width;
    enc->height = rgbFrame->height;
    enc->pix_fmt = AV_PIX_FMT_RGB24;
    enc->time_base = { 1, 25 };

    if (avcodec_open2(enc, codec, nullptr) < 0) {
        avcodec_free_context(&enc);
        return false;
    }

    int ret = avcodec_send_frame(enc, rgbFrame);
    if (ret < 0) {
        avcodec_free_context(&enc);
        return false;
    }

    AVPacket* pkt = av_packet_alloc();
    ret = avcodec_receive_packet(enc, pkt);
    bool ok = false;
    if (ret >= 0) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, filename.c_str(), L"wb") == 0 && f) {
            fwrite(pkt->data, 1, pkt->size, f);
            fclose(f);
            ok = true;
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    avcodec_free_context(&enc);
    return ok;
}

// ─── 提取单个帧 (解码 + 色彩转换 + PNG 编码) ──────────────────────────
static bool ExtractOneFrame(AVFormatContext* fmt_ctx, AVStream* st,
                             AVCodecContext* dec_ctx, int streamIdx,
                             int64_t targetFrameIdx, AVRational timeBase,
                             const wchar_t* outFilename)
{
    // timeBase = 每帧的秒数 (例如 {1,30} 表示 1/30 秒/帧)
    // 把帧索引 × timeBase = 该帧的秒级时间戳 → 转换为流的 time_base 单位
    int64_t targetPts = av_rescale_q(targetFrameIdx, timeBase, st->time_base);

    // seek 到目标帧之前最近的 keyframe
    int ret = av_seek_frame(fmt_ctx, streamIdx, targetPts, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) return false;

    // 刷新解码器内部状态
    avcodec_flush_buffers(dec_ctx);

    SwsContext* sws_ctx = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVFrame* rgbFrame = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();

    bool found = false;
    int64_t decodedCount = 0;
    const int64_t maxDecode = std::max<int64_t>(targetFrameIdx + 500, 2000); // 防止无限循环

    while (av_read_frame(fmt_ctx, pkt) >= 0) {
        if (g_threadCancelled.load()) {
            av_packet_unref(pkt);
            break;
        }

        if (pkt->stream_index != streamIdx) {
            av_packet_unref(pkt);
            continue;
        }

        ret = avcodec_send_packet(dec_ctx, pkt);
        av_packet_unref(pkt);

        while (ret >= 0) {
            ret = avcodec_receive_frame(dec_ctx, frame);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) goto cleanup;

            // 检查是否到达目标帧 (用 pts 比对)
            int64_t ptsToUse = frame->pts;
            if (ptsToUse == AV_NOPTS_VALUE) {
                ptsToUse = frame->pkt_dts;
            }
            if (ptsToUse == AV_NOPTS_VALUE) {
                ptsToUse = frame->best_effort_timestamp;
            }
            if (ptsToUse == AV_NOPTS_VALUE) {
                // 无时间戳，用解码计数估算
                ptsToUse = av_rescale_q(decodedCount, timeBase, st->time_base);
            }
            int64_t curFrameIdx = av_rescale_q(ptsToUse, st->time_base, timeBase);

            if (curFrameIdx >= targetFrameIdx) {
                // 找到了! 色彩转换 + 编码 PNG
                sws_ctx = sws_getContext(
                    frame->width, frame->height, (AVPixelFormat)frame->format,
                    frame->width, frame->height, AV_PIX_FMT_RGB24,
                    SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws_ctx) goto cleanup;

                rgbFrame->format = AV_PIX_FMT_RGB24;
                rgbFrame->width  = frame->width;
                rgbFrame->height = frame->height;
                av_frame_get_buffer(rgbFrame, 0);

                sws_scale(sws_ctx,
                    frame->data, frame->linesize, 0, frame->height,
                    rgbFrame->data, rgbFrame->linesize);

                SaveFrameAsPNG(rgbFrame, outFilename);
                found = true;
                goto cleanup;
            }

            decodedCount++;
            if (decodedCount > maxDecode) {
                goto cleanup;
            }
        }
    }

cleanup:
    sws_freeContext(sws_ctx);
    av_frame_free(&frame);
    av_frame_free(&rgbFrame);
    av_packet_free(&pkt);
    return found;
}

// ─── 工作线程: 处理一组目标帧 ─────────────────────────────────────────
struct WorkerArgs {
    int workerId;
    size_t startIdx;        // targetFrames 中的起始索引
    size_t endIdx;          // targetFrames 中的结束索引 (不含)
    const std::vector<int64_t>* targetFrames;
    std::wstring outDir;    // 输出目录 (拷贝, self-contained)
    std::string videoPathUtf8;
    int videoStreamIdx;
    AVCodecID codecId;
    AVRational timeBase;
    int decodeThreads;      // 每个 worker 内部解码线程数
};

static void WorkerThread(WorkerArgs* args, std::atomic<size_t>* globalSaved,
                          std::atomic<float>* globalProgress) {
    // 每个 worker 打开自己的格式上下文和解码器
    AVFormatContext* fmt_ctx = nullptr;
    if (avformat_open_input(&fmt_ctx, args->videoPathUtf8.c_str(), nullptr, nullptr) < 0) {
        delete args;
        return;
    }
    avformat_find_stream_info(fmt_ctx, nullptr);

    AVStream* st = fmt_ctx->streams[args->videoStreamIdx];
    AVCodecParameters* par = st->codecpar;

    const AVCodec* dec = avcodec_find_decoder(args->codecId);
    if (!dec) {
        avformat_close_input(&fmt_ctx);
        delete args;
        return;
    }

    AVCodecContext* dec_ctx = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(dec_ctx, par);
    dec_ctx->thread_count = args->decodeThreads;    // FFmpeg 内部多线程解码
    if (avcodec_open2(dec_ctx, dec, nullptr) < 0) {
        avcodec_free_context(&dec_ctx);
        avformat_close_input(&fmt_ctx);
        delete args;
        return;
    }

    const auto& targets = *args->targetFrames;
    const size_t totalTargets = targets.size();

    for (size_t i = args->startIdx; i < args->endIdx && i < targets.size(); i++) {
        if (g_threadCancelled.load()) break;

        wchar_t filename[MAX_PATH];
        swprintf_s(filename, L"%s\\frame_%04d.png",
                   args->outDir.c_str(), (int)(i + 1));

        if (ExtractOneFrame(fmt_ctx, st, dec_ctx, args->videoStreamIdx,
                            targets[i], args->timeBase, filename)) {
            size_t done = globalSaved->fetch_add(1) + 1;
            *globalProgress = (float)done / (float)totalTargets;
        }
    }

    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt_ctx);
    delete args;
}

// ─── 启动后台转换 (支持多线程并行) ────────────────────────────────────
static void StartConversion() {
    if (g_converting) return;

    g_converting = true;
    g_conversionDone = false;
    g_conversionError = false;
    g_progress = 0.0f;
    g_statusText = "正在提取帧...";
    g_conversionErrorMsg.clear();
    g_actualOutputCount = 0;
    g_threadCancelled = false;
    g_threadProgress = 0.0f;
    g_threadDone = false;
    g_threadError = false;
    g_threadErrorMsg.clear();

    std::filesystem::create_directories(g_outputDir);

    g_conversionThread = std::thread([] {
        try {
            // ── 1. 打开视频获取基本信息 ──────────────────────────────
            std::string pathUtf8 = WToStr(g_videoPath);

            AVFormatContext* fmt_ctx = nullptr;
            if (avformat_open_input(&fmt_ctx, pathUtf8.c_str(), nullptr, nullptr) < 0)
                throw std::runtime_error("无法打开视频文件。");
            if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
                avformat_close_input(&fmt_ctx);
                throw std::runtime_error("无法获取视频流信息。");
            }

            int videoIdx = -1;
            for (unsigned i = 0; i < fmt_ctx->nb_streams; i++) {
                if (fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                    videoIdx = (int)i;
                    break;
                }
            }
            if (videoIdx == -1) {
                avformat_close_input(&fmt_ctx);
                throw std::runtime_error("未找到视频流。");
            }

            AVStream* st = fmt_ctx->streams[videoIdx];
            AVCodecParameters* par = st->codecpar;
            AVCodecID codecId = par->codec_id;     // 保存 codec_id (后面会 close fmt_ctx)
            AVRational timeBase = av_guess_frame_rate(fmt_ctx, st, nullptr);
            if (timeBase.num <= 0 || timeBase.den <= 0) {
                timeBase = st->avg_frame_rate;
                if (timeBase.num <= 0 || timeBase.den <= 0)
                    timeBase = av_make_q(30, 1);
            }
            timeBase = av_inv_q(timeBase); // 转为秒/帧

            // 计算总帧数
            int64_t totalFrames = st->nb_frames;
            if (totalFrames <= 0) {
                double dur = fmt_ctx->duration > 0
                    ? fmt_ctx->duration / (double)AV_TIME_BASE : g_videoDuration;
                if (dur <= 0 && st->duration > 0) dur = st->duration * av_q2d(st->time_base);
                double fps = av_q2d(st->avg_frame_rate);
                if (fps <= 0.0) fps = av_q2d(st->r_frame_rate);
                if (fps <= 0.0) fps = 30.0;
                if (dur > 0.0) totalFrames = (int64_t)(dur * fps);
            }
            if (totalFrames <= 0) totalFrames = 1000;

            // ── 2. 计算目标帧列表 ────────────────────────────────────
            std::vector<int64_t> targetFrames;
            switch (g_extractMode) {
            case ExtractMode::ByCount: {
                int N = g_outputCount;
                if (N == 1) {
                    targetFrames.push_back(totalFrames / 2);
                } else {
                    for (int i = 0; i < N; i++) {
                        int64_t idx = totalFrames * i / (N - 1);
                        if (idx >= totalFrames) idx = totalFrames - 1;
                        targetFrames.push_back(idx);
                    }
                }
                break;
            }
            case ExtractMode::ByTime: {
                double interval = g_extractIntervalSec;
                if (interval <= 0.0) interval = 1.0;
                double fps = av_q2d(st->avg_frame_rate);
                if (fps <= 0.0) fps = av_q2d(st->r_frame_rate);
                if (fps <= 0.0) fps = 30.0;
                double frameInterval = interval * fps;
                for (int64_t idx = 0; idx < totalFrames; idx += (int64_t)frameInterval)
                    targetFrames.push_back(idx);
                break;
            }
            case ExtractMode::ByFrame: {
                int step = g_extractFrameStep;
                if (step <= 0) step = 1;
                for (int64_t idx = 0; idx < totalFrames; idx += step)
                    targetFrames.push_back(idx);
                break;
            }
            }
            if (targetFrames.empty() && totalFrames > 0)
                targetFrames.push_back(0);

            avformat_close_input(&fmt_ctx);
            size_t totalTargets = targetFrames.size();
            if (totalTargets == 0)
                throw std::runtime_error("没有需要提取的帧。");

            // ── 3. 确定 worker 数量 ──────────────────────────────────
            int numWorkers = g_threadCount;
            if (numWorkers < 1) numWorkers = 1;
            if (numWorkers > (int)totalTargets) numWorkers = (int)totalTargets;
            int perWorker = (int)totalTargets / numWorkers;
            int remainder = (int)totalTargets % numWorkers;

            // ── 4. 启动 workers ──────────────────────────────────────
            std::atomic<size_t> globalSaved{0};
            std::vector<std::thread> workers;

            for (int w = 0; w < numWorkers; w++) {
                size_t startIdx = (w == 0) ? 0 : (w * perWorker + std::min<int>(w, remainder));
                size_t endIdx   = startIdx + perWorker + (w < remainder ? 1 : 0);

                WorkerArgs* args = new WorkerArgs{
                    w,
                    startIdx, endIdx,
                    &targetFrames,
                    std::wstring(g_outputDir),  // 拷贝到 std::wstring
                    pathUtf8,
                    videoIdx,
                    codecId,
                    timeBase,
                    std::max(1, g_threadCount / numWorkers)  // 每个 worker 内部解码线程数
                };

                workers.emplace_back(&WorkerThread, args, &globalSaved, &g_threadProgress);
            }

            // ── 5. 等待所有 workers 完成 ─────────────────────────────
            for (auto& t : workers) {
                if (t.joinable()) t.join();
            }

            g_actualOutputCount = (int)globalSaved.load();
            g_threadProgress = 1.0f;

            if (g_threadCancelled.load() && g_actualOutputCount < (int)totalTargets) {
                throw std::runtime_error("已取消。");
            }

        } catch (const std::exception& e) {
            g_threadError = true;
            g_threadErrorMsg = e.what();
        }
        g_threadDone = true;
    });
}

// ─── 轮询转换进度 ────────────────────────────────────────────────────
static void PollConversion() {
    if (!g_converting) return;

    g_progress = g_threadProgress.load();

    if (g_threadDone.load()) {
        if (g_conversionThread.joinable()) {
            g_conversionThread.join();
        }

        if (g_threadError.load()) {
            g_converting = false;
            g_conversionError = true;
            g_conversionErrorMsg = g_threadErrorMsg;
            g_statusText = "转换失败";
        } else {
            g_converting = false;
            g_conversionDone = true;
            g_progress = 1.0f;
            g_statusText = "转换完成!";
        }
    }
}

// ─── 文件/文件夹选择对话框 ────────────────────────────────────────────
static bool OpenFileDialog(wchar_t* outPath, DWORD outSize, const wchar_t* title,
                           const wchar_t* filter = L"视频文件\0*.mp4;*.avi;*.mkv;*.mov;*.wmv;*.flv;*.webm;*.m4v\0所有文件\0*.*\0")
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool needUninit = SUCCEEDED(hr);

    IFileOpenDialog* pDlg = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(&pDlg));
    if (SUCCEEDED(hr) && pDlg) {
        pDlg->SetTitle(title);

        COMDLG_FILTERSPEC filters[] = {
            { L"视频文件", L"*.mp4;*.avi;*.mkv;*.mov;*.wmv;*.flv;*.webm;*.m4v;*.ts;*.mts;*.m2ts" },
            { L"所有文件", L"*.*" },
        };
        pDlg->SetFileTypes(2, filters);

        hr = pDlg->Show(nullptr);
        if (SUCCEEDED(hr)) {
            IShellItem* pItem = nullptr;
            hr = pDlg->GetResult(&pItem);
            if (SUCCEEDED(hr) && pItem) {
                PWSTR path = nullptr;
                hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &path);
                if (SUCCEEDED(hr) && path) {
                    wcscpy_s(outPath, outSize / sizeof(wchar_t), path);
                    CoTaskMemFree(path);
                }
                pItem->Release();
            }
        }
        pDlg->Release();
        if (needUninit) CoUninitialize();
        return (outPath[0] != L'\0');
    }

    if (needUninit) CoUninitialize();

    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner   = nullptr;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile   = outPath;
    ofn.nMaxFile    = outSize / sizeof(wchar_t);
    outPath[0]      = L'\0';
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle  = title;

    return GetOpenFileNameW(&ofn) == TRUE;
}

static bool OpenFolderDialog(wchar_t* outPath, DWORD outSize, const wchar_t* title) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool needUninit = SUCCEEDED(hr);

    IFileOpenDialog* pDlg = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(&pDlg));
    if (SUCCEEDED(hr) && pDlg) {
        DWORD options;
        pDlg->GetOptions(&options);
        pDlg->SetOptions(options | FOS_PICKFOLDERS);
        pDlg->SetTitle(title);

        hr = pDlg->Show(nullptr);
        if (SUCCEEDED(hr)) {
            IShellItem* pItem = nullptr;
            hr = pDlg->GetResult(&pItem);
            if (SUCCEEDED(hr) && pItem) {
                PWSTR path = nullptr;
                hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &path);
                if (SUCCEEDED(hr) && path) {
                    wcscpy_s(outPath, outSize / sizeof(wchar_t), path);
                    CoTaskMemFree(path);
                }
                pItem->Release();
            }
        }
        pDlg->Release();
        if (needUninit) CoUninitialize();
        return (outPath[0] != L'\0');
    }

    if (needUninit) CoUninitialize();
    return false;
}

// ─── 初始化视频路径相关默认值 ─────────────────────────────────────────
static void OnVideoPathChanged() {
    g_videoInfoLoaded = false;
    g_videoInfoError.clear();
    g_videoDuration = 0;

    if (g_videoPath[0] != L'\0') {
        std::filesystem::path vpath(g_videoPath);
        auto stem = vpath.stem().wstring();
        auto outDir = vpath.parent_path() / (L"frames_" + stem);
        wcscpy_s(g_outputDir, outDir.c_str());
    }

    LoadVideoInfo();
    RecalcEstimatedCount();
}

// ─── D3D11 设备创建 / 清理 ───────────────────────────────────────────
bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
        featureLevelArray, 2, D3D11_SDK_VERSION,
        &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED)
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags,
            featureLevelArray, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res != S_OK) return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

// ─── Win32 窗口过程 ───────────────────────────────────────────────────
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg) {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        g_ResizeWidth  = (UINT)LOWORD(lParam);
        g_ResizeHeight = (UINT)HIWORD(lParam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// ─── 主函数 ───────────────────────────────────────────────────────────
int main(int, char**) {
    bool ffmpegFound = true; // 不再依赖外部 ffmpeg.exe

    ImGui_ImplWin32_EnableDpiAwareness();
    float mainScale = ImGui_ImplWin32_GetDpiScaleForMonitor(
        MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));

    WNDCLASSEXW wc = {
        sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L,
        GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr,
        L"视频转PNG", nullptr
    };
    RegisterClassExW(&wc);

    int winW = (int)(1000 * mainScale);
    int winH = (int)(700 * mainScale);
    HWND hwnd = CreateWindowW(
        wc.lpszClassName, L"视频转 PNG — Video to PNG Converter",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, winW, winH,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(mainScale);
    style.FontScaleDpi = mainScale;

    ImFont* mainFont = nullptr;
    ImFontConfig fontCfg;
    fontCfg.MergeMode         = false;
    fontCfg.OversampleH       = 2;
    fontCfg.OversampleV       = 2;

    const char* fontPaths[] = {
        "C:\\Windows\\Fonts\\msyh.ttc",
        "C:\\Windows\\Fonts\\msyh.ttf",
        "C:\\Windows\\Fonts\\simhei.ttf",
        "C:\\Windows\\Fonts\\SIMLI.TTF",
        "C:\\Windows\\Fonts\\SIMYOU.TTF",
    };
    for (auto fp : fontPaths) {
        mainFont = io.Fonts->AddFontFromFileTTF(
            fp, 16.0f * mainScale, &fontCfg,
            io.Fonts->GetGlyphRangesChineseFull());
        if (mainFont) break;
    }

    if (!mainFont) {
        io.Fonts->AddFontDefault();
    }

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    ImVec4 clearColor = ImVec4(0.12f, 0.12f, 0.13f, 1.00f);

    // ─── 主循环 ───────────────────────────────────────────────────────
    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (g_SwapChainOccluded &&
            g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            Sleep(10);
            continue;
        }
        g_SwapChainOccluded = false;

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        PollConversion();

        // ─── ImGui 渲染 ───────────────────────────────────────────────
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##MainWindow", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);

        ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "视频转 PNG");
        ImGui::SameLine();
        ImGui::Text("— 从视频中提取指定数量的 PNG 帧");
        ImGui::Separator();
        ImGui::Spacing();

        // ── 输入文件 ─────────────────────────────────────────────────
        ImGui::AlignTextToFramePadding();
        ImGui::Text("输入视频:");
        ImGui::SameLine();

        char videoPathUtf8[MAX_PATH * 3] = {};
        WideCharToMultiByte(CP_UTF8, 0, g_videoPath, -1, videoPathUtf8, sizeof(videoPathUtf8), nullptr, nullptr);
        float btnW_v = ImGui::CalcTextSize("选择视频...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - btnW_v - ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputText("##VideoPath", videoPathUtf8, sizeof(videoPathUtf8), ImGuiInputTextFlags_ReadOnly);
        ImGui::SameLine();
        if (ImGui::Button("选择视频...")) {
            wchar_t tmp[MAX_PATH] = {};
            if (OpenFileDialog(tmp, sizeof(tmp), L"选择视频文件")) {
                wcscpy_s(g_videoPath, tmp);
                OnVideoPathChanged();
            }
        }

        if (ImGui::BeginDragDropTarget()) {
            const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("FILES");
            if (payload && payload->DataSize > 0) {
                const wchar_t* files = (const wchar_t*)payload->Data;
                if (files && files[0]) {
                    wcscpy_s(g_videoPath, files);
                    OnVideoPathChanged();
                }
            }
            ImGui::EndDragDropTarget();
        }

        // ── 输出目录 ─────────────────────────────────────────────────
        ImGui::AlignTextToFramePadding();
        ImGui::Text("输出目录:");
        ImGui::SameLine();

        char outDirUtf8[MAX_PATH * 3] = {};
        WideCharToMultiByte(CP_UTF8, 0, g_outputDir, -1, outDirUtf8, sizeof(outDirUtf8), nullptr, nullptr);
        float btnW_o = ImGui::CalcTextSize("选择目录...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - btnW_o - ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputText("##OutputDir", outDirUtf8, sizeof(outDirUtf8), ImGuiInputTextFlags_ReadOnly);
        ImGui::SameLine();
        if (ImGui::Button("选择目录...")) {
            wchar_t tmp[MAX_PATH] = {};
            if (OpenFolderDialog(tmp, sizeof(tmp), L"选择输出目录")) {
                wcscpy_s(g_outputDir, tmp);
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // ── 视频信息 ─────────────────────────────────────────────────
        if (g_videoPath[0] != L'\0') {
            if (g_videoInfoLoading) {
                ImGui::Text("正在分析视频...");
            } else if (!g_videoInfoError.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "错误: %s", g_videoInfoError.c_str());
            } else if (g_videoInfoLoaded) {
                ImGui::Text("视频信息:");
                ImGui::BulletText("分辨率: %d x %d", g_videoWidth, g_videoHeight);
                ImGui::BulletText("时长: %.2f 秒", g_videoDuration);
                ImGui::BulletText("帧率: %.2f fps", g_videoFPS);
                ImGui::BulletText("总帧数: %lld", (long long)g_videoTotalFrames);
            }
            ImGui::Spacing();
        }

        // ── 抽帧模式 ─────────────────────────────────────────────────
        const char* modeNames[] = { "按数量均匀提取", "按时间间隔(秒)", "按帧间隔" };
        int modeIdx = (int)g_extractMode;
        ImGui::Text("抽帧模式:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(220 * mainScale);
        if (ImGui::Combo("##ExtractMode", &modeIdx, modeNames, IM_ARRAYSIZE(modeNames))) {
            g_extractMode = (ExtractMode)modeIdx;
            RecalcEstimatedCount();
        }

        if (g_extractMode == ExtractMode::ByCount) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("输出数量:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(250 * mainScale);
            if (ImGui::SliderInt("##OutputCount", &g_outputCount, g_outputCountMin, g_outputCountMax,
                                 "%d", ImGuiSliderFlags_AlwaysClamp)) {
                if (g_outputCount < g_outputCountMin) g_outputCount = g_outputCountMin;
                if (g_outputCount > g_outputCountMax) g_outputCount = g_outputCountMax;
                RecalcEstimatedCount();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(最多 %d 帧)", g_outputCountMax);
        } else if (g_extractMode == ExtractMode::ByTime) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("间隔(秒):");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150 * mainScale);
            if (ImGui::InputDouble("##IntervalSec", &g_extractIntervalSec, 0.1, 1.0, "%.2f")) {
                if (g_extractIntervalSec < 0.01) g_extractIntervalSec = 0.01;
                RecalcEstimatedCount();
            }
        } else if (g_extractMode == ExtractMode::ByFrame) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("每隔 N 帧:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150 * mainScale);
            if (ImGui::InputInt("##FrameStep", &g_extractFrameStep, 1, 10)) {
                if (g_extractFrameStep < 1) g_extractFrameStep = 1;
                RecalcEstimatedCount();
            }
        }

        ImGui::TextDisabled("预计输出: %d 张 PNG", g_estimatedOutputCount);

        // ── 并行线程数 ──────────────────────────────────────────────
        {
            int cores = (int)std::thread::hardware_concurrency();
            if (cores < 1) cores = 4;
            if (g_threadCountMax > cores) g_threadCountMax = cores;
            if (g_threadCount > g_threadCountMax) g_threadCount = g_threadCountMax;

            ImGui::AlignTextToFramePadding();
            ImGui::Text("并行线程:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180 * mainScale);
            ImGui::SliderInt("##ThreadCount", &g_threadCount, g_threadCountMin, g_threadCountMax,
                             "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine();
            ImGui::TextDisabled("(CPU 核心: %d)", cores);
            ImGui::Spacing();
        }

        ImGui::Spacing();

        // ── 转换按钮 ─────────────────────────────────────────────────
        bool canConvert = ffmpegFound && g_videoPath[0] != L'\0' &&
                          g_videoInfoLoaded && !g_converting;
        if (!canConvert) ImGui::BeginDisabled();

        if (ImGui::Button("开始转换", ImVec2(140 * mainScale, 40 * mainScale))) {
            StartConversion();
        }
        if (!canConvert) ImGui::EndDisabled();

        if (g_converting) {
            ImGui::SameLine();
            if (ImGui::Button("取消", ImVec2(80 * mainScale, 40 * mainScale))) {
                g_threadCancelled = true;
            }
        }

        ImGui::Spacing();

        // ── 进度条 ───────────────────────────────────────────────────
        if (g_converting || g_conversionDone || g_conversionError) {
            ImGui::ProgressBar(g_progress, ImVec2(-1, 20 * mainScale));
            ImGui::Text("%s", g_statusText.c_str());

            if (g_converting && g_progress > 0) {
                ImGui::SameLine();
                ImGui::TextDisabled("(%.0f%%)", g_progress * 100.0f);
            }
        }

        if (g_conversionDone) {
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f),
                               "✔ PNG 文件已保存至:");
            ImGui::SameLine();
            ImGui::Text("%s", WToStr(g_outputDir).c_str());

            ImGui::SameLine();
            if (ImGui::Button("打开文件夹")) {
                ShellExecuteW(nullptr, L"explore", g_outputDir, nullptr, nullptr, SW_SHOWNORMAL);
            }

            ImGui::Spacing();
            if (g_actualOutputCount == 0) {
                int count = 0;
                std::filesystem::path outDir(g_outputDir);
                if (std::filesystem::exists(outDir)) {
                    for (auto& entry : std::filesystem::directory_iterator(outDir)) {
                        if (entry.is_regular_file() && entry.path().extension() == L".png") {
                            count++;
                        }
                    }
                }
                g_actualOutputCount = count;
            }
            ImGui::Text("实际生成了 %d 张 PNG 图片。", g_actualOutputCount);
        }

        if (g_conversionError) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                               "✘ %s", g_conversionErrorMsg.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // ── 使用提示 ─────────────────────────────────────────────────
        ImGui::TextDisabled("使用说明:");
        ImGui::BulletText("1. 点击「选择视频...」选择视频文件（或拖拽视频到窗口）");
        ImGui::BulletText("2. 设置输出目录（默认为视频所在目录下的 frames_<视频名> 子目录）");
        ImGui::BulletText("3. 选择抽帧模式并设置参数（按数量/时间/帧间隔）");
        ImGui::BulletText("4. 点击「开始转换」运行 FFmpeg API 提取帧");
        ImGui::BulletText("5. 输出文件命名格式: frame_0001.png, frame_0002.png, ...");

        ImGui::End();

        // ─── 渲染到屏幕 ──────────────────────────────────────────────
        ImGui::Render();
        const float clear[4] = {
            clearColor.x * clearColor.w,
            clearColor.y * clearColor.w,
            clearColor.z * clearColor.w,
            clearColor.w
        };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        HRESULT hr = g_pSwapChain->Present(1, 0);
        g_SwapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    // ─── 清理 ────────────────────────────────────────────────────────
    if (g_conversionThread.joinable()) {
        g_threadCancelled = true;
        g_conversionThread.join();
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return 0;
}
