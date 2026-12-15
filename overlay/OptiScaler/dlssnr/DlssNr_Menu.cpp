#include "pch.h"
#include <menu/ChineseText.h>
#include "DlssNrFeature_Vk.h"

#include "DlssNr.h"
#include "DlssNr_ExposureScan.h"


#include <Config.h>
#include <menu/menu_common.h>
#include <hooks/Streamline_Hooks.h>
#include <framegen/synced/FGMeter.h>

#include <imgui/imgui.h>

#include <shellapi.h>

#include <string>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace DlssNr
{

// The "(?)" marker every control carries, matching the rest of the menu.
static void HelpMarker(const char* tip)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        ImGui::TextUnformatted(tip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// A slider that only writes its value when the handle is released.
//
// Some controls -- intensity, the structure and tone strengths -- are read by the model once, when
// the feature is built, so changing one rebuilds the whole feature. Writing on every pixel of a drag
// meant a rebuild per frame, felt as the picture hitching while you scrub. The slider still tracks
// live under the cursor; only the commit that triggers the rebuild waits for release. Cheap controls
// that are just shader constants (detail, colour, paper white) do not use this -- they can afford to
// apply live.
static bool DeferredSlider(const char* label, CustomOptional<float>* opt, float mn, float mx,
                           float def, const char* fmt = "%.2f")
{
    static std::unordered_map<std::string, float> pending;

    auto it = pending.find(label);
    float value = it != pending.end() ? it->second : opt->value_or_default();
    bool changed = false;

    if (ImGui::SliderFloat(label, &value, mn, mx, fmt))
        pending[label] = value;

    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        auto committed = pending.find(label);

        if (committed != pending.end())
        {
            *opt = std::clamp(committed->second, mn, mx);
            pending.erase(committed);
            changed = true;
        }
    }

    ImGui::SameLine();

    const std::string resetId = std::string("Reset##") + label;
    if (ImGui::SmallButton(resetId.c_str()))
    {
        *opt = def;
        pending.erase(std::string(label));   // drop any in-flight drag so the reset actually sticks
        changed = true;
    }

    return changed;
}

// A folded group, closed until opened: the essentials sit above, everything here is optional.
static bool BeginGroup(const char* label)
{
    ImGui::Spacing();
    return ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth);
}

// Shown in a group whose settings belong to the edit cache while it is off.
static bool CacheNeeded(Config* config)
{
    if (config->DlssNrCacheEnabled.value_or_default())
        return false;

    ImGui::TextDisabled("这些选项需要启用编辑缓存。请在“快速设置”中开启，选择任一预设也会开启。");
    return true;
}

// On or off, and what it is doing: the first thing anyone looks for.
static void SectionStatus(Config* config)
{
    bool enabled = config->DlssNrEnabled.value_or_default();
    if (ImGui::Checkbox("Enable Neural Rendering", &enabled))
        config->DlssNrEnabled = enabled;

    HelpMarker("在超分辨率输出上合成细节，再交给帧生成。\n\n请在 OptiScaler 旁放置两个文件，注意文件名只差一个字符：\nnvngx_dlssnr.dll　NVIDIA 模型（约 165 MB，需自行提供）\nnvngx.dll_dlssnr.dll　转发库（约 13 KB，已随包提供）\n此功能直接调用未公开的接口，无官方支持。");

    // The toggle can be bound to a key, and nobody would think to look for it under Keybinds
    // unless told. Dimmed, because it is a note rather than a setting.
    ImGui::TextDisabled("Can be toggled with a key -- bind it under Keybinds, \"Neural Rendering\".");

    // Either backend. The two keep separate state, and on a native Vulkan game the D3D12 side
    // is never touched -- so asking only that one reports "waiting for the upscaler" over a pass
    // that is demonstrably running.
    const bool vulkan = DlssNr::IsRunningVk();

    // Turning the pass off does not release the model, so the feature handle stays alive and
    // IsRunning keeps answering yes. Reporting a cost from that was wrong in the way that matters
    // most: the toggle is how anyone A/Bs this, so the one moment the number is read is the one
    // moment it describes the frame before last.
    if (!enabled)
    {
        ImGui::TextDisabled("Off. The model stays loaded, so turning this back on is immediate.");
    }
    else if (!DlssNr::IsRunning() && !vulkan)
    {
        const char* reason = DlssNr::FailureReason();

        if (reason[0] != 0)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), "本次运行已停用，原因是 %s。", ChineseText(reason));
            ImGui::SameLine();

            if (ImGui::SmallButton("Retry"))
                DlssNr::RetryAfterFailure();
        }
        else if (enabled)
            ImGui::TextUnformatted("Waiting for the upscaler to run.");
    }
    else
    {
        // The cost belongs here rather than only in the upscaler's breakdown: that tooltip needs
        // OptiScaler's own upscaler to have run, and with native DLSS passing through there is
        // nothing in it to hang this off.
        // Either backend's timer. They measure the same thing by different means, and only one
        // of them is running.
        const auto ms = vulkan ? DlssNr::LastGpuTimeVk() : DlssNr::LastGpuTime();

        // With "Apply the model" off the pass STILL RUNS (so Hold-frame A/B can toggle its edit on
        // a frozen frame) -- it only outputs the clean frame. So the cost is real, and saying so
        // stops the reading looking like a bug. Enable Neural Rendering off is what zeroes it.
        const char* runSuffix =
            !config->DlssNrApplyModel.value_or_default() ? "（模型运行中，效果已隐藏）" : "";

        if (ms.has_value())
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "运行中%s，每帧 %.2f 毫秒%s",
                               vulkan ? "（Vulkan 原生）" : "", ms.value(), runSuffix);
        else if (vulkan)
            // Measured but not yet read: the first few frames are still in the query ring.
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "Vulkan 原生运行中，已处理 %llu 帧%s",
                               DlssNr::FramesVk(), runSuffix);
        else
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "运行中。%s", runSuffix);

        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("这里统计整个流程，包括中间复制、模型和最终合成。只计模型会低估耗时。\n可与窗口底部的帧时间对照。");
    }
}

// Quick setup: a preset, where the model runs, its style, and how often it runs. Enough on its own.
static void SectionQuickSetup(Config* config)
{
    // Measured presets (Control, RTX 4070, 1440p, DLSS Balanced, rendered fps; vanilla 34 fps,
    // flicker 0.6%, added detail x1.11):
    //   Max quality  after the upscaler, full size, every frame      34 fps
    //   Quality      before the upscaler (pre-SR), every frame        47 fps, detail x1.12, 0.49%
    //   Balanced     after the upscaler, 67%, every other frame       48 fps, detail x1.12, 0.53%
    //   Performance  pre-SR, every other frame                        55 fps, detail x1.09, 0.58%
    auto preset = [&](unsigned int interval, float scale, float temporal, bool preSr)
    {
        config->DlssNrCacheEnabled = true;
        config->DlssNrCacheInterval = interval;
        config->DlssNrCacheAdaptive = interval > 1;
        config->DlssNrCacheAdaptiveThreshold = 0.10f;
        config->DlssNrCacheHighDecay = 1.0f;
        config->DlssNrCacheDepthTolerance = 0.10f;
        config->DlssNrCacheColourTolerance = 0.50f;
        config->DlssNrCacheRefreshBlend = 1.0f;
        config->DlssNrCacheModelHistory = 1u;
        config->DlssNrCacheBilateral = true;
        config->DlssNrCacheCrossfade = true;
        config->DlssNrCacheSoftRefresh = true;
        config->DlssNrCacheStabilize = 0.5f;
        config->DlssNrCacheDespeckle = true;
        config->DlssNrCacheTemporal = temporal;
        config->DlssNrCacheLowTemporal = 0.95f;
        config->DlssNrCacheFingerprint = true;
        config->DlssNrCacheContext = true;
        config->DlssNrCacheFingerprintTolerance = 0.25f;
        config->DlssNrCacheSurfaceFill = true;
        config->DlssNrCacheCrossfadeFrames = 0u;
        config->DlssNrCacheGuided = false;
        config->DlssNrCacheAging = false;
        config->DlssNrCacheAdaptiveSpeed = true;
        config->DlssNrCacheAdaptiveMin = 2u;
        config->DlssNrCacheAntiPop = true;
        config->DlssNrCacheAntiPopRate = 0.75f;
        config->DlssNrCacheMotionPriority = 0.5f;
        config->DlssNrCacheBudgetMs = 0.0f;
        config->DlssNrCacheStillMax = 8u;
        config->DlssNrCacheStillHold = true;
        config->DlssNrPasses = 1u;
        config->DlssNrPreSr = preSr;
        config->DlssNrWorkingScale = scale;
        config->DlssNrJbuUpsample = scale < 0.999f;
        config->DlssNrTransfer = 1u;
        // The x8 preset turns these off; every other preset puts them back.
        config->DlssNrPreSrReduced = false;
        // The model in the background needs the pass after the upscaler: left on, it silently moved the
        // pre-SR presets (x8 above all) back after the upscaler and took their frame rate with it.
        config->DlssNrCacheAsync = false;
        config->DlssNrCacheFingerprint = true;
        config->DlssNrCacheSurfaceFill = true;
        config->DlssNrCacheAntiPop = true;
        DlssNr::SetCompareMode(DlssNr::CompareMode::Yours);
        DlssNr::RequestSettleReset();
    };

    ImGui::TextUnformatted("Presets:");
    ImGui::SameLine();

    // The model every frame after the upscaler with the edge-aware enlargement: at 4K, 67% is what a
    // tester on an RTX 5090 found indistinguishable from the stock pass at 3.8 ms instead of 5.15.
    if (ImGui::SmallButton("Max quality"))
    {
        // At least 1440 lines for the model: 67% at 4K, full size at 1440p and below, where 67% visibly
        // loses detail (measured in Control with Ray Reconstruction at 1440p: x1.16 against x1.41).
        const float outH = ImGui::GetIO().DisplaySize.y;
        preset(1, outH > 0.0f ? std::clamp(1440.0f / outH, 0.67f, 1.0f) : 1.0f, 0.5f, false);
    }

    ImGui::SameLine();

    // The full look: after the upscaler (works with Ray Reconstruction too), the Natural style, two
    // model passes -- a stronger effect than one pass -- and the model every other frame so the two
    // passes cost about what one pass every frame does.
    if (ImGui::SmallButton("Strong"))
    {
        preset(2, 0.67f, 0.5f, false);
        config->DlssNrPasses = 2u;
        config->DlssNrStyle = 1u;
    }

    ImGui::SameLine();

    if (ImGui::SmallButton("Quality"))
        preset(1, 0.67f, 0.5f, true);

    ImGui::SameLine();

    if (ImGui::SmallButton("Balanced"))
        preset(2, 0.67f, 0.5f, false);

    ImGui::SameLine();

    if (ImGui::SmallButton("Performance"))
        preset(2, 0.67f, 0.5f, true);

    ImGui::SameLine();

    // Frame rate first: the model every 8th frame, before the upscaler and reduced to half the render
    // resolution, so the frame it runs on is cheap and the frame times stay even; the anti-ghosting
    // fingerprint, the same-surface fill and the light pop-in smoothing off. The Last of Us (RTX 4070,
    // 1440p): 77.3 fps against 66.7 for x8 after the upscaler, frame-time swing 1.8 ms against 2.3 (p99
    // 6.1 against 8.9). Where pre-SR cannot run it falls back after the upscaler, model at 50%.
    if (ImGui::SmallButton("x8"))
    {
        preset(8, 0.5f, 0.5f, true);
        config->DlssNrPreSrReduced = true;
        config->DlssNrCacheFingerprint = false;
        config->DlssNrCacheSurfaceFill = false;
        config->DlssNrCacheAntiPop = false;
    }

    HelpMarker("选择预设后仍可微调。以下为《控制》实测（RTX 4070，1440p，DLSS 均衡，按真实渲染帧计）。原版 34 FPS，闪烁 0.6%，细节倍率 1.11。\n\n最高画质　超分后逐帧处理，模型高度至少 1440 行（4K 用 67%，1440p 用全尺寸），保留原版观感并降低 4K 开销。\n强效　超分后用自然风格隔帧处理两遍，效果加倍且细节相当。启用光线重建时从 26 提升到 32 FPS。\n质量　超分前逐帧处理，47 FPS，保留全部细节，闪烁降至 0.49%。\n均衡　超分后以 67% 分辨率隔帧处理，48 FPS，适合无法在超分前运行的游戏。\n性能　超分前隔帧处理，55 FPS，细节倍率 1.09。\nx8　帧率优先，超分前以一半渲染分辨率每 8 帧处理一次，关闭抗重影。《最后生还者》实测 77 FPS，超分后 x8 为 67 FPS，前者帧时间更稳。\n\n搭配帧生成时，建议保持真实帧率在约 45 FPS 以上，倍率用 2～3 倍。真实帧的质量会影响生成帧。");

    // Where the model runs.
    int placement = config->DlssNrPreSr.value_or_default() ? 1 : 0;

    if (ImGui::RadioButton("After the upscaler", placement == 0))
        config->DlssNrPreSr = false;

    ImGui::SameLine();

    if (ImGui::RadioButton("Before the upscaler (pre-SR)", placement == 1))
        config->DlssNrPreSr = true;

    HelpMarker("选择模型处理阶段。\n\n超分后（默认）处理最终全尺寸画面。\n超分前在 DLSS 超分辨率读取颜色之前处理渲染画面。以 1440p 的 DLSS 均衡模式为例，输入从 2560×1440 降为 1484×835，像素数约为原来的 1/2.9。超分时的时域累积能稳定新增细节。此时通常无需再缩小模型分辨率或使用边缘感知放大。\n\n适用于通过 DLSS 超分辨率运行的 D3D12 游戏。切换会重建一次模型。");

    if (placement == 1)
    {
        ScopedIndent reducedIndent {};
        bool reduced = config->DlssNrPreSrReduced.value_or_default();

        if (ImGui::Checkbox("Reduced model before the upscaler", &reduced))
            config->DlssNrPreSrReduced = reduced;

        HelpMarker("对渲染画面也使用下方模型分辨率和边缘感知放大。可减少模型运行帧的开销，长间隔时帧率更高、帧时间更稳。关闭后使用完整渲染分辨率。");
    }

    // The model's look. Moved up from the Model section: it changes the picture more than any
    // other single setting, and it is the first thing to match when comparing with RenoDX.
    int style = (int) std::min(config->DlssNrStyle.value_or_default(), 2u);
    ImGui::TextUnformatted("Model style:");
    ImGui::SameLine();

    if (ImGui::RadioButton("Default##style", style == 0))
        config->DlssNrStyle = 0u;

    ImGui::SameLine();

    if (ImGui::RadioButton("Natural##style", style == 1))
        config->DlssNrStyle = 1u;

    ImGui::SameLine();

    if (ImGui::RadioButton("Cinematic##style", style == 2))
        config->DlssNrStyle = 2u;

    HelpMarker("模型自身的处理风格，对观感影响最大。\n\n默认　效果最强，增强局部对比和光影，可能过饱和或风格化。\n自然　保留细节，肤色和影调更接近游戏原貌，RenoDX 常用。\n电影　减弱高光和过度处理，呈现电影质感。\n\n更改后会稍等片刻再重建模型。名称来自社区测试，NVIDIA 未提供正式名称。");

    bool cacheOn = config->DlssNrCacheEnabled.value_or_default();

    if (ImGui::Checkbox("Reuse the model's edit between runs (edit cache)", &cacheOn))
        config->DlssNrCacheEnabled = cacheOn;

    HelpMarker("每 N 帧运行一次模型，其余帧复用逐像素变化比例。游戏仍逐帧绘制草木和角色等全部内容，沿运动矢量移动缓存，并逐像素核对深度与颜色后叠加。\n\n低频光照和色调尽量保留，历史失效时借用邻近像素。高频细节仅在检查通过时保留，并随时间淡出。\n\n关闭即为原版神经渲染。定格、对比或调试视图开启时暂停。仅支持 D3D12。");

    if (cacheOn)
    {
        ScopedIndent cacheIndent {};

        if (DlssNr::IsRunningVk())
        {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                               "D3D12 only: this game runs the Vulkan path, where it does nothing.");
        }
        else
        {
            const auto st = DlssNr::GetCacheStatus();
            const unsigned long long total = st.refreshes + st.cached;

            if (total > 0)
            {
                ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f),
                                   "模型运行帧占 %.0f%%，平均每帧 %.2f 毫秒",
                                   100.0 * (double) st.refreshes / (double) total, st.averageMs);
                ImGui::TextDisabled("上次运行原因为 %s。此后新显露 %.1f%%（上一帧 %.1f%%）。",
                                    ChineseText(st.lastRefreshReason), 100.0f * st.cumulativeRejected,
                                    100.0f * st.lastRejected);
            }
            else
            {
                ImGui::TextUnformatted("Waiting for the model to run.");
            }
        }

        int interval = (int) config->DlssNrCacheInterval.value_or_default();

        if (ImGui::SliderInt("Max frames between runs", &interval, 1, 8))
            config->DlssNrCacheInterval = (uint32_t) std::clamp(interval, 1, 16);

        HelpMarker("每隔指定帧数至少运行一次。设为 2 或 3 可将模型开销降至约一半或三分之一，另有少量复用开销。设为 1 时逐帧运行，下方滤镜仍可稳定画面。");

        bool adaptive = config->DlssNrCacheAdaptive.value_or_default();

        if (ImGui::Checkbox("Adapt to motion", &adaptive))
            config->DlssNrCacheAdaptive = adaptive;

        if (adaptive)
        {
            const auto st = DlssNr::GetCacheStatus();
            static const char* regimeNames[] = { "静止，频率减半",
                                                 "移动，按设定间隔运行",
                                                 "快速移动，频率加倍" };
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", ChineseText(regimeNames[std::clamp(st.regime, 0, 2)]));
        }

        HelpMarker("根据画面变化幅度分三档调整，避免不规则间隔造成闪烁。\n静止时频率减半，最长每 8 帧一次。\n移动时按上方间隔运行。\n快速移动时频率加倍，以处理更多新内容。\n仅当运动幅度明显跨档时才切换。");
    }
}

// Look: how much of the model's edit lands, and where.
static void SectionLook(Config* config)
{
    float transfer = config->DlssNrTransferStrength.value_or_default();
    if (ImGui::SliderFloat("Detail strength", &transfer, 0.0f, 2.0f, "%.2f"))
        config->DlssNrTransferStrength = transfer;

    ImGui::SameLine();
    if (ImGui::SmallButton("Reset##detail"))
        config->DlssNrTransferStrength = 1.0f;

    HelpMarker("控制原始超分画面与模型结果的混合程度。模型会输出完整画面，亮度先按原图校准，再与原图混合。\n\n0 为原始超分结果，1 为模型画面。超过 1 会继续放大差异，适合检查效果，之后建议调低。要增强观感可先调此项。“强度”由模型自行解释。");

    float colour = config->DlssNrColourStrength.value_or_default();
    if (ImGui::SliderFloat("Colour strength", &colour, 0.0f, 4.0f, "%.2f"))
        config->DlssNrColourStrength = colour;

    ImGui::SameLine();
    if (ImGui::SmallButton("Reset##colour"))
        config->DlssNrColourStrength = 1.0f;

    HelpMarker("控制是否同时采用模型的色彩。\n0 保留游戏色相，只采用模型亮度。1 使用模型色彩并限制在 AP1 色域内。\n\n在两张完整图像间插值，避免直接叠加色差导致暖色偏绿。超过 1 会在保留色相的同时提高饱和度，并在显示色域边缘平滑过渡，避免高光色块。");

    static const char* regionNames[] = { "Whole frame", "Scenery only (keep characters)",
                                         "Foreground only" };
    int region = (int) config->DlssNrRegionMask.value_or_default();
    if (region < 0 || region > 2)
        region = 0;
    if (ImGui::Combo("Region", &region, regionNames, IM_ARRAYSIZE(regionNames)))
        config->DlssNrRegionMask = (uint32_t) region;

    HelpMarker("按深度限制 DLSS 5 的显示区域。\n仅景物会保留近处角色和面部原貌，只处理后景。仅前景则相反。\n模型仍分析整幅画面以保持光照一致，仅在输出时应用遮罩，开销不到 1 毫秒。选择整个画面可恢复原有效果。");

    if (region != 0)
    {
        float distance = config->DlssNrRegionMaskDistance.value_or_default();
        if (ImGui::SliderFloat("Near distance", &distance, 2.0f, 2000.0f, "%.0f", ImGuiSliderFlags_Logarithmic))
            config->DlssNrRegionMaskDistance = std::max(distance, 0.01f);

        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##maskdistance"))
            config->DlssNrRegionMaskDistance = 40.0f;

        HelpMarker("近景边界以深度缓冲单位表示（距离与相机近裁剪面的比值，各游戏不同）。第三人称角色可从 40 开始，打开“显示遮罩”并调整至覆盖目标。");

        float softness = config->DlssNrRegionMaskSoftness.value_or_default();
        if (ImGui::SliderFloat("Edge softness", &softness, 0.05f, 2.0f, "%.2f 档"))
            config->DlssNrRegionMaskSoftness = std::max(softness, 0.01f);

        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##masksoftness"))
            config->DlssNrRegionMaskSoftness = 0.5f;

        HelpMarker("以近景距离为中心，按距离倍频档位向两侧过渡。范围越宽边缘越隐蔽，越窄越贴合轮廓。");

        float strength = config->DlssNrRegionMaskStrength.value_or_default();
        if (ImGui::SliderFloat("Mask strength", &strength, 0.0f, 1.0f, "%.2f"))
            config->DlssNrRegionMaskStrength = std::clamp(strength, 0.0f, 1.0f);

        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##maskstrength"))
            config->DlssNrRegionMaskStrength = 1.0f;

        HelpMarker("遮罩区域恢复原图的比例。1 完全保留原图，0.5 保留一半 DLSS 5 效果，0 关闭遮罩。");

        bool ignoreFloor = config->DlssNrRegionMaskIgnoreFloor.value_or_default();
        if (ImGui::Checkbox("Ignore the ground", &ignoreFloor))
            config->DlssNrRegionMaskIgnoreFloor = ignoreFloor;

        HelpMarker("仅将角色、道具和立柱等直立表面视为近景，排除相机下方的地面。关闭时遮住距离内的所有物体。");

        bool show = config->DlssNrRegionMaskShow.value_or_default();
        if (ImGui::Checkbox("Show mask", &show))
            config->DlssNrRegionMaskShow = show;

        HelpMarker("以洋红色标出保留原图的区域，调好距离后请关闭。并排对比和调试视图会暂停遮罩。");
    }

    // Steady in motion.
    {
        bool steady = config->DlssNrMotionFade.value_or_default() > 0.0f;

        if (ImGui::Checkbox("Steady in motion (no torn grass on fast turns)", &steady))
            config->DlssNrMotionFade = steady ? 1.0f : 0.0f;

        HelpMarker("DLSS 5 新增细节难以跟随细小的运动物体，快速转向时草木会撕裂，帧生成还会复制撕裂。《巫师 3》中同速移动时草木稳定性约降低 30%。\n开启后，像素移动越快越接近原图。静止或慢速时保留 DLSS 5。实时生效，“显示遮罩”以青色标出恢复区域。");

        if (steady)
        {
            float amount = config->DlssNrMotionFade.value_or_default();
            if (ImGui::SliderFloat("How much at speed", &amount, 0.05f, 1.0f, "%.2f"))
                config->DlssNrMotionFade = std::clamp(amount, 0.05f, 1.0f);

            HelpMarker("移动最快的像素恢复原图的比例，1 为完全恢复。");

            float start = config->DlssNrMotionFadeStart.value_or_default();
            float end = config->DlssNrMotionFadeEnd.value_or_default();

            if (ImGui::SliderFloat("From (px per frame)", &start, 0.0f, 60.0f, "%.0f"))
                config->DlssNrMotionFadeStart = std::max(start, 0.0f);

            if (ImGui::SliderFloat("To (px per frame)", &end, 1.0f, 120.0f, "%.0f"))
                config->DlssNrMotionFadeEnd = std::max(end, config->DlssNrMotionFadeStart.value_or_default() + 1.0f);

            HelpMarker("每个渲染帧中画面移动多少像素时开始和完成原图恢复。数值越小，运动越稳，DLSS 5 效果越弱。");

            bool skip = config->DlssNrMotionFadeSkipModel.value_or_default();
            if (ImGui::Checkbox("Skip the model on fast turns (+fps)", &skip))
                config->DlssNrMotionFadeSkipModel = skip;

            HelpMarker("超过终止速度后基本只显示原图。启用编辑缓存时改为每 8 帧运行一次，视角减速后立即恢复原频率，为帧生成留出性能。");

            bool show = config->DlssNrRegionMaskShow.value_or_default();
            if (ImGui::Checkbox("Show mask##steady", &show))
                config->DlssNrRegionMaskShow = show;
        }
    }
}

// The frame rate check: optimised, vanilla or off, live, with the frames the game renders.
static void SectionLive(Config* config)
{
    {
        const auto live = DlssNr::GetLiveStats();
        int mode = (int) DlssNr::GetCompareMode();

        if (ImGui::RadioButton("Optimised (your settings)", mode == 0))
            DlssNr::SetCompareMode(DlssNr::CompareMode::Yours);

        ImGui::SameLine();

        if (ImGui::RadioButton("Vanilla", mode == 1))
            DlssNr::SetCompareMode(DlssNr::CompareMode::Vanilla);

        ImGui::SameLine();

        if (ImGui::RadioButton("Off##compare", mode == 2))
            DlssNr::SetCompareMode(DlssNr::CompareMode::Off);

        HelpMarker("即时切换神经渲染模式，保留全部设置。\n优化　使用下方设置。\n原版　超分后逐帧以全尺寸运行，不跨帧复用。\n关闭　停用神经渲染。\n\n按对比键（默认 F6，可重新绑定）循环切换，屏幕会短暂显示下方信息。\n游戏计数器可能包含生成帧且受刷新率限制。例如 31 FPS ×6 为 186，48 FPS ×6 为 288，但在 240 Hz 屏幕上可能限制在约 225。真实帧率相差 55%，会影响延迟、流畅度和重影。此处统计真实渲染帧。");

        if (live.valid)
        {
            const ImVec4 tint = !live.enabled ? ImVec4(0.6f, 0.6f, 0.6f, 1.0f)
                                : live.compare == DlssNr::CompareMode::Vanilla ? ImVec4(0.95f, 0.6f, 0.3f, 1.0f)
                                                                               : ImVec4(0.4f, 0.9f, 0.5f, 1.0f);

            static const char* kStyleShort[] = { "Default", "Natural", "Cinematic" };

            if (live.enabled)
                ImGui::TextColored(tint, "渲染 %.1f FPS，DLSS 5 耗时 %.2f 毫秒\n模型 %u×%u %s%s，%s，%u 遍%s",
                                   live.renderedFps, live.nrMs, live.modelWidth, live.modelHeight,
                                   live.preSr ? "超分前" : "超分后",
                                   live.cache ? "，编辑缓存已开启" : "", ChineseText(kStyleShort[std::min(live.style, 2u)]),
                                   live.passes, live.passes > 1 ? "" : "");
            else
                ImGui::TextColored(tint, "渲染 %.1f FPS，神经渲染已关闭", live.renderedFps);
        }

        bool show = config->DlssNrShowStats.value_or_default();

        if (ImGui::Checkbox("Keep that line on screen", &show))
            config->DlssNrShowStats = show;
    }
}

// Performance: model resolution and passes, the model in the background, frame generation pacing.
// What injecting NVIDIA's frame generation into a game without it needs, and what is missing. OptiScaler loads
// Streamline from a "streamline" folder beside itself (StreamlineProxy::LoadStreamline); without it the output
// silently falls back to none at startup. Checked once a second, not every frame.
static void InjectedFGStatus()
{
    static const wchar_t* files[] = { L"sl.interposer.dll", L"sl.common.dll", L"sl.dlss_g.dll",
                                      L"sl.reflex.dll",     L"sl.pcl.dll",    L"nvngx_dlssg.dll" };
    static std::string missing;
    static std::filesystem::path folder;
    static double checkedAt = -10.0;

    if (ImGui::GetTime() - checkedAt > 1.0)
    {
        checkedAt = ImGui::GetTime();
        folder = std::filesystem::path(Config::Instance()->MainDllPath.value_or(L".")) / L"streamline";
        missing.clear();

        for (const auto* f : files)
        {
            std::error_code ec;

            if (!std::filesystem::exists(folder / f, ec))
                missing += (missing.empty() ? "" : ", ") + wstring_to_string(f);
        }
    }

    const auto api = State::Instance().swapchainApi;

    if (api == API::Vulkan || api == API::DX11)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                           "Injected frame generation needs DirectX 12: switch the game to DX12.");
        return;
    }

    if (missing.empty())
    {
        ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f), "NVIDIA frame generation files: found.");
        return;
    }

    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), "缺少 NVIDIA 帧生成文件：%s",
                       missing.c_str());
    ImGui::TextWrapped("请放入 %s。可从支持 DLSS 帧生成的游戏目录（主程序旁的 sl.*.dll 和 nvngx_dlssg.dll）或 NVIDIA Streamline SDK 获取。保存后重启游戏。",
                       wstring_to_string(folder.wstring()).c_str());

    if (ImGui::Button("Open the folder##slfolder"))
    {
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// Frame generation, all of it in one place: what generates the frames, how many, and how they reach the screen.
//
// NVIDIA DLSS Frame Generation covers both cases. A game that ships it: its multiplier is overridden as it reaches
// Streamline ("As in game" leaves the game's choice). A game without it: OptiScaler injects NVIDIA's (Frame Gen output
// "DLSSG"), which needs a restart the first time. Synced FG, OptiScaler's own, stays as an experimental choice.
static void SectionFrameGen(Config* config)
{
    auto& state = State::Instance();
    const bool native = state.dlssgGameNative && state.activeFgOutput != FGOutput::DLSSG;
    const bool fgOn = config->FGEnabled.value_or_default();

    // What generates the frames: 0 off, 1 NVIDIA, 2 Synced FG.
    int type = 0;

    if (config->FGOutput.value_or_default() == FGOutput::Synced && fgOn)
        type = 2;
    else if (native)
        type = config->FGDLSSGOverrideInterpolationCount.has_value() &&
                       config->FGDLSSGOverrideInterpolationCount.value() == 0 &&
                       !config->FGDLSSGOverrideForceDMFG.value_or_default()
                   ? 0
                   : 1;
    else
        type = config->FGOutput.value_or_default() == FGOutput::DLSSG && fgOn ? 1 : 0;

    // Speckle cleanup: before the upscaler, so it helps whatever generates the frames (and the real ones).
    {
        bool cleanup = config->FGSpeckleCleanup.value_or_default();

        if (ImGui::Checkbox("Speckle cleanup (dots on fast turns)", &cleanup))
            config->FGSpeckleCleanup = cleanup;

        HelpMarker("光追效果尤其是环境光遮蔽依靠历史帧平滑少量采样。快速转向会丢失历史，孤立亮暗点经超分后形成网点，再被帧生成复制。\n此项在超分前只清除运动区域中明显偏离邻域的像素，保留边缘和静止画面。无论是否开启 DLSS 5 或帧生成均可实时生效。");

        if (cleanup)
        {
            ImGui::SameLine(0.0f, 16.0f);
            bool debug = config->FGSpeckleCleanupDebug.value_or_default();

            if (ImGui::Checkbox("Show it##checker", &debug))
                config->FGSpeckleCleanupDebug = debug;

            HelpMarker("用红色标出清理区域，正常情况下只在快速转向时出现。");

            float strength = config->FGSpeckleCleanupStrength.value_or_default();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);

            if (ImGui::SliderFloat("Cleanup strength", &strength, 0.0f, 1.0f, "%.2f"))
                config->FGSpeckleCleanupStrength = strength;
        }
    }


    // Synced FG is only listed while it is the one picked (from OptiScaler's Frame Gen tab): NVIDIA's frame
    // generation is better on every card it runs on.
    static const char* types[] = { "Off", "NVIDIA DLSS Frame Generation", "Synced FG (experimental)" };
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);

    if (ImGui::Combo("Frame generation##fgtype", &type, types, type == 2 ? 3 : 2))
    {
        if (type == 0)
        {
            if (native)
            {
                config->FGDLSSGOverrideForceDMFG = false;
                config->FGDLSSGOverrideInterpolationCount = 0;
                StreamlineHooks::updateDlssgOptions();
            }

            if (config->FGOutput.value_or_default() == FGOutput::DLSSG ||
                config->FGOutput.value_or_default() == FGOutput::Synced)
            {
                config->FGEnabled = false;
            }
        }
        else if (type == 1)
        {
            if (native)
            {
                if (config->FGOutput.value_or_default() == FGOutput::Synced)
                    config->FGEnabled = false;

                // Back on: the game's own choice.
                config->FGDLSSGOverrideInterpolationCount.reset();
                config->FGDLSSGOverrideForceDMFG = false;
                StreamlineHooks::updateDlssgOptions();
            }
            else
            {
                config->FGInput = FGInput::Upscaler;
                config->FGOutput = FGOutput::DLSSG;
                config->FGEnabled = true;

                if (state.activeFgOutput == FGOutput::DLSSG)
                    state.fgChanged = true;
            }
        }
        else
        {
            config->FGInput = FGInput::Upscaler;
            config->FGOutput = FGOutput::Synced;
            config->FGEnabled = true;

            if (state.activeFgOutput == FGOutput::Synced)
                state.fgChanged = true;
        }
    }

    HelpMarker("在此选择帧生成方式并设置参数。\nNVIDIA DLSS 帧生成画质最佳。原生支持的游戏需先在游戏内开启，再用下方选项覆盖倍率。其他游戏由 OptiScaler 加载，首次需保存设置并重启游戏。\n同步帧生成为 OptiScaler 自带的实验性方案。");

    // Restart needed: the output picked is not the one running.
    const FGOutput wanted = type == 1 && !native ? FGOutput::DLSSG : type == 2 ? FGOutput::Synced : state.activeFgOutput;

    if (type != 0 && wanted != state.activeFgOutput)
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Save the settings and restart the game to start it.");

    // Injected into a game without it: what it needs, and what is missing.
    if (type == 1 && !native)
        InjectedFGStatus();

    if (type == 1)
    {
        // The multiplier: 0 Off, 1..5 = 2x..6x, 6 Dynamic; -1 the game's own.
        int current = 1;

        if (native)
        {
            if (config->FGDLSSGOverrideForceDMFG.value_or_default())
                current = 6;
            else if (config->FGDLSSGOverrideInterpolationCount.has_value())
                current = std::clamp(config->FGDLSSGOverrideInterpolationCount.value(), 1, 5);
            else
                current = -1;
        }
        else
        {
            current = config->FGDLSSGForceDMFG.value_or_default()
                          ? 6
                          : std::clamp(config->FGDLSSGInterpolationCount.value_or_default(), 1, 5);
        }

        static const char* names[] = { "Off", "2x", "3x", "4x", "5x", "6x", "Dynamic" };
        const bool autoMultiplier = config->FGAutoMultiplier.value_or_default();
        ImGui::BeginDisabled(autoMultiplier);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);

        if (ImGui::BeginCombo("Multiplier##nvfg", current < 0 ? "As in game" : names[current]))
        {
            if (native && ImGui::Selectable("As in game", current < 0))
            {
                config->FGDLSSGOverrideInterpolationCount.reset();
                config->FGDLSSGOverrideForceDMFG = false;
                StreamlineHooks::updateDlssgOptions();
            }

            for (int i = 1; i < IM_ARRAYSIZE(names); i++)
            {
                // NVIDIA's Dynamic MFG only where NVIDIA runs it (an RTX 50); the auto multiplier does it elsewhere.
                if (i == 6 && !state.dlssgGameDMFGSupported && current != 6)
                    continue;

                // Never offer more than NVIDIA allows on this GPU: the entry stays visible, greyed, with the reason.
                const bool allowed = i == 6 || !state.dlssgMfgMax.has_value() || i <= state.dlssgMfgMax.value();
                const std::string label =
                    allowed ? std::string(names[i]) : std::string(names[i]) + "  (you need to use MFG  unlock by renodx)";

                if (!ImGui::Selectable(label.c_str(), current == i, allowed ? 0 : ImGuiSelectableFlags_Disabled))
                    continue;

                if (native)
                {
                    config->FGDLSSGOverrideForceDMFG = i == 6;

                    if (i != 6)
                        config->FGDLSSGOverrideInterpolationCount = i;

                    StreamlineHooks::updateDlssgOptions();
                }
                else
                {
                    config->FGDLSSGForceDMFG = i == 6;

                    if (i != 6)
                        config->FGDLSSGInterpolationCount = i;
                }
            }

            ImGui::EndCombo();
        }

        HelpMarker("每个真实帧对应的显示帧数。实时生效并覆盖游戏设置。\n“跟随游戏”沿用游戏原生 DLSS 帧生成倍率。“动态”由 NVIDIA 逐帧选择倍率以匹配刷新率。RTX 50 系列支持 3～6 倍，较早型号仅支持 2 倍。不支持的倍率会变灰。");

        ImGui::EndDisabled();

        if (state.dlssgMfgMax.has_value())
        {
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::TextDisabled("NVIDIA 在此最高允许 %d 倍", state.dlssgMfgMax.value() + 1);

            // More than NVIDIA allows (a value saved on another GPU, or in the ini): Streamline refuses it and stays at
            // its maximum.
            const int picked = native ? (config->FGDLSSGOverrideInterpolationCount.has_value()
                                             ? config->FGDLSSGOverrideInterpolationCount.value()
                                             : 0)
                                      : config->FGDLSSGInterpolationCount.value_or_default();

            if (picked > state.dlssgMfgMax.value())
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                                   "此显卡仅允许 %d 倍，当前以 %d 倍运行。请选择 %d 倍或更低。",
                                   state.dlssgMfgMax.value() + 1, state.dlssgMfgMax.value() + 1,
                                   state.dlssgMfgMax.value() + 1);
        }

        // The auto multiplier: our Dynamic MFG, for any card NVIDIA's frame generation runs on.
        {
            bool autoOn = autoMultiplier;

            if (ImGui::Checkbox("Auto multiplier##nvfg", &autoOn))
                config->FGAutoMultiplier = autoOn;

            HelpMarker("根据真实帧率自动选择 2～6 倍，使显示帧率略低于目标（默认按屏幕刷新率）。NVIDIA 动态多帧生成仅限 RTX 50 系列，此项适用于可运行 NVIDIA 帧生成的设备。减少多余生成帧可降低伪影和延迟。倍率仅取整数，延迟升档、立即降档。关闭后恢复手动倍率。");

            if (autoOn)
            {
                const FGMeter::Snapshot m = FGMeter::Get();
                ImGui::SameLine(0.0f, 16.0f);

                if (m.autoMultiplier > 0)
                    ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f), "当前 %d 倍（目标 %.0f FPS）", m.autoMultiplier,
                                       m.target);
                else
                    ImGui::TextDisabled("waiting for frame generation to run");

                float target = config->FGAutoMultiplierTarget.value_or_default();
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);

                if (ImGui::SliderFloat("Target fps (0 = display)##nvfg", &target, 0.0f, 480.0f, "%.0f"))
                    config->FGAutoMultiplierTarget = target;

                HelpMarker("自动倍率使显示帧率略低于此值。设为 0 时取屏幕刷新率的 95%，留出余量。");
            }
        }

        // The meter: what frame generation actually delivers.
        {
            bool meter = config->FGMeter.value_or_default();

            if (ImGui::Checkbox("Frame generation meter##nvfg", &meter))
                config->FGMeter = meter;

            HelpMarker("在 NVIDIA 帧生成下层的真实交换链测量显示帧率、渲染帧率和实际倍率。\n准时、堆叠、延迟反映提交节奏。堆叠帧紧随前帧，几乎等于丢失。重复帧指场景运动时仍与上帧相同的生成帧。排队帧会增加延迟。\n每 5 秒记录一次。测量点为提交端，无法直接反映屏幕输出。");

            if (meter)
            {
                const FGMeter::Snapshot m = FGMeter::Get();

                if (!m.valid)
                {
                    ImGui::TextDisabled("Measuring...");
                }
                else
                {
                    ImGui::Text("显示 %.0f FPS，渲染 %.1f FPS，倍率 %.2f", m.shownFps, m.renderedFps, m.multiplier);

                    if (m.refresh > 0.0)
                    {
                        ImGui::SameLine(0.0f, 12.0f);

                        if (m.shownFps > m.refresh * 1.01)
                            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "超过屏幕刷新率 %.0f Hz！", m.refresh);
                        else
                            ImGui::TextDisabled("屏幕 %.0f Hz", m.refresh);
                    }

                    const ImVec4 good(0.4f, 0.85f, 0.4f, 1.0f);
                    const ImVec4 warn(1.0f, 0.75f, 0.3f, 1.0f);
                    const ImVec4 bad(1.0f, 0.45f, 0.35f, 1.0f);

                    // Handed over a batch at a time: NVIDIA's flip metering spaces them in the driver, after us.
                    if (m.stacked > 0.5)
                    {
                        ImGui::TextDisabled("Handed over in batches (flip metering spaces them in the driver)");
                    }
                    else
                    {
                        ImGui::TextColored(m.onTime >= 0.9 ? good : m.onTime >= 0.75 ? warn : bad, "准时 %.0f%%",
                                           m.onTime * 100.0);
                        ImGui::SameLine(0.0f, 12.0f);
                        ImGui::TextColored(m.stacked <= 0.02 ? good : m.stacked <= 0.08 ? warn : bad,
                                           "堆叠 %.0f%%", m.stacked * 100.0);
                        ImGui::SameLine(0.0f, 12.0f);
                        ImGui::TextDisabled("延迟 %.0f%%", m.late * 100.0);
                    }

                    ImGui::SameLine(0.0f, 12.0f);

                    if (m.duplicatesKnown)
                        ImGui::TextColored(m.duplicates <= 0.05 ? good : m.duplicates <= 0.2 ? warn : bad,
                                           "重复 %.0f%%", m.duplicates * 100.0);
                    else
                        ImGui::TextDisabled("duplicates: move the camera");

                    if (m.queued >= 0)
                    {
                        ImGui::SameLine(0.0f, 12.0f);
                        ImGui::TextDisabled("排队 %d 帧", m.queued);
                    }

                    // Tearing: a frame flipped while the display is still drawing the one before.
                    ImGui::TextColored(m.tearRisk <= 0.01 ? good : m.tearRisk <= 0.05 ? warn : bad,
                                       "撕裂风险 %.0f%%", m.tearRisk * 100.0);
                    ImGui::SameLine(0.0f, 12.0f);
                    ImGui::TextDisabled("允许撕裂 %.0f%%，快于单次刷新 %.0f%%，同步间隔 %d",
                                        m.tearingAllowed * 100.0, m.fasterThanScan * 100.0, m.syncInterval);
                }
            }
        }

        // The game's own DLSS-G instead of NVIDIA's download.
        {
            static const bool useGameAtStart = Config::Instance()->FGDLSSGUseGameDll.value_or_default();
            bool useGame = config->FGDLSSGUseGameDll.value_or_default();

            if (ImGui::Checkbox("Use the game's DLSS-G version", &useGame))
                config->FGDLSSGUseGameDll = useGame;

            HelpMarker("NVIDIA 会在线下载并优先加载新版 DLSS 帧生成。开启此项可使用游戏自带版本。");

            if (useGame != useGameAtStart)
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Save the settings and restart the game to apply.");
        }

        // NVIDIA's flip metering: frames released at their time by the display engine. An RTX 50 has it in hardware;
        // with multi frame generation unlocked on an RTX 40 it is asked for all the same. Off, NVIDIA's DLSS-G paces
        // the frames itself, in software, as it does for 2x on an RTX 40. Read when NVAPI is first asked: restart.
        static const bool flipAtStart = !Config::Instance()->DisableFlipMetering.value_or_default();
        bool flip = !config->DisableFlipMetering.value_or_default();

        if (ImGui::Checkbox("NVIDIA flip metering", &flip))
            config->DisableFlipMetering = !flip;

        HelpMarker("由 NVIDIA 控制帧释放时机。RTX 50 系列有显示引擎硬件支持，解锁多帧生成的 RTX 40 系列也会请求此功能，但缺少相应硬件。\nRTX 4070 在《巫师 3》6 倍时，开启会一次提交 6 帧并排队 6 帧。关闭后由帧生成自行安排，96～98% 准时，无堆叠，仅排队 1 帧，真实帧率约降低 1 FPS，仍可用 6 倍。RTX 40 建议关闭。需重启。");

        if (flip != flipAtStart)
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Save the settings and restart the game to apply.");

        // The display, as NVIDIA's frame pacing sees it: G-SYNC dropping out is tearing or stutter.
        if (state.slGsyncOff >= 0)
        {
            if (state.slGsyncOff == 0)
                ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f), "G-SYNC active");
            else
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "G-SYNC off right now");

            ImGui::SameLine(0.0f, 12.0f);
            ImGui::TextDisabled("垂直同步%s，%s，驱动垂直同步%s，已中断 %d 次",
                                state.slVsyncOn == 1 ? "开启" : state.slVsyncOn == 0 ? "关闭" : "?",
                                state.slIndependentFlip == 1   ? "直接显示"
                                : state.slIndependentFlip == 0 ? "由 Windows 合成"
                                                               : "?",
                                state.slDrsVsync[0] != 0 ? state.slDrsVsync : "?", state.slGsyncSwitches);

            HelpMarker("数据来自 NVIDIA 帧生成。直接显示时 G-SYNC 才能工作。窗口模式或叠加层触发 Windows 合成可能导致撕裂或卡顿。启动和菜单中偶尔中断属正常。游戏中频繁中断时，可在 NVIDIA 控制面板选择窗口和全屏模式，或关闭叠加层。");
        }
    }
    else if (type == 2)
    {
        int synced = (int) std::clamp(config->FGSyncedFrames.value_or_default(), 1u, 3u) - 1;
        static const char* syncedNames[] = { "2x", "3x", "4x" };
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);

        if (ImGui::Combo("Multiplier##synced", &synced, syncedNames, IM_ARRAYSIZE(syncedNames)))
            config->FGSyncedFrames = (uint32_t) synced + 1;

        HelpMarker("OptiScaler 使用游戏的运动矢量和深度生成帧，实时生效。");

        bool syncedDebug = config->FGSyncedDebug.value_or_default();

        if (ImGui::Checkbox("Tint generated frames", &syncedDebug))
            config->FGSyncedDebug = syncedDebug;

        HelpMarker("给生成帧加上淡绿色，便于检查是否均匀插入真实帧之间。");
    }
}

static void GroupPerformance(Config* config)
{
    int passes = (int) std::clamp(config->DlssNrPasses.value_or_default(), 1u, 30u);

    if (ImGui::SliderInt("Model passes", &passes, 1, 30))
        config->DlssNrPasses = (uint32_t) std::clamp(passes, 1, 30);

    HelpMarker("与 RenoDX 的多遍处理类似，每遍用独立模型和时域历史继续处理上一遍的输出，最后只和游戏画面合成一次，叠加细节的同时避免反复加重色彩。\n\n每增加一遍就要额外占用显存，在模型运行帧也要多算一次。新的一遍在当前帧构建，下一帧启用，以免卡顿。1 为普通单遍，混合风格一般用到 3 遍。");

    if (passes > 3)
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                           "%d 遍约需 %d 倍计算量，显存中保留 %d 个模型。建议搭配编辑缓存。",
                           passes, passes, passes);

    // A style per pass after the first: inherit (the main style) by default, or stacked looks.
    if (passes > 1 && ImGui::TreeNode("Style of each pass"))
    {
        std::vector<int> styles;
        {
            const std::string list = config->DlssNrPassStyles.value_or_default();
            size_t start = 0;

            while (!list.empty() && start <= list.size() && styles.size() < 29)
            {
                const size_t end = std::min(list.find(',', start), list.size());
                const std::string token = list.substr(start, end - start);
                char* stop = nullptr;
                const long v = std::strtol(token.c_str(), &stop, 10);
                styles.push_back(stop != token.c_str() && v >= 0 && v <= 2 ? (int) v : -1);
                start = end + 1;
            }
        }

        styles.resize(std::max<size_t>(styles.size(), (size_t) passes - 1), -1);

        static const char* names[] = { "Inherit", "Default", "Natural", "Cinematic" };
        static const char* mainNames[] = { "Default", "Natural", "Cinematic" };
        bool changed = false;

        ImGui::TextDisabled("第 1 遍：%s（上方模型风格）",
                            ChineseText(mainNames[std::min(config->DlssNrStyle.value_or_default(), 2u)]));

        for (int p = 2; p <= passes; p++)
        {
            int choice = styles[p - 2] + 1;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
            const std::string label = "Pass " + std::to_string(p) + "##passstyle" + std::to_string(p);

            if (ImGui::Combo(label.c_str(), &choice, names, IM_ARRAYSIZE(names)))
            {
                styles[p - 2] = choice - 1;
                changed = true;
            }
        }

        HelpMarker("首遍之后可单独选择风格或继承主风格。例如三遍可用“自然＋默认＋电影”或“自然＋自然＋电影”。切换风格只重建对应的一遍。");

        if (ImGui::SmallButton("All inherit"))
        {
            std::fill(styles.begin(), styles.end(), -1);
            changed = true;
        }

        if (changed)
        {
            // Trailing inherits are dropped, so an all-inherit list is empty, as before.
            while (!styles.empty() && styles.back() < 0)
                styles.pop_back();

            std::string list;

            for (size_t i = 0; i < styles.size(); i++)
                list += (i ? "," : "") + std::to_string(styles[i]);

            config->DlssNrPassStyles = list;
        }

        ImGui::TreePop();
    }

    const bool preSrOn = config->DlssNrPreSr.value_or_default();

    // Any percentage, rather than a handful of steps somebody chose in advance. The lower bound
    // is 25%: below that the model is working on so little of the picture that its answer no
    // longer survives being enlarged onto it.
    // Applied when the handle is let go, not while it is moving.
    //
    // Every distinct value here is a different working size, and a different working size tears
    // down the scratch textures and rebuilds the model. Writing it on each pixel of a drag meant
    // dozens of rebuilds in a second, which is felt as the whole frame hitching. The slider still
    // reads live; only the commit waits.
    static int pendingScale = -1;

    int scalePercent = pendingScale >= 0
                           ? pendingScale
                           : (int) lroundf(config->DlssNrWorkingScale.value_or_default() * 100.0f);

    if (preSrOn)
        ImGui::BeginDisabled();

    if (ImGui::SliderInt("Model resolution", &scalePercent, 25, 200, "%d%%"))
        pendingScale = scalePercent;

    if (ImGui::IsItemDeactivatedAfterEdit() && pendingScale >= 0)
    {
        config->DlssNrWorkingScale = std::clamp(pendingScale, 25, 200) / 100.0f;
        pendingScale = -1;
    }

    if (preSrOn)
        ImGui::EndDisabled();

    HelpMarker("模型处理尺寸占整帧的比例，开销约与比例平方成正比，宽高减半时耗时约为四分之一。只缩小模型输入，底图始终保留原分辨率。\n\n放大后光影保留较好，细微结构会变柔和。实测 67% 搭配边缘感知放大时，稳定性与 100% 相当，开销约为三分之一。超分前模式通常已使用较低分辨率。");

    if (scalePercent > 100 && !preSrOn)
    {
        ImGui::TextDisabled("超采样 %.2f 倍：模型以高于原生的分辨率运行，再缩回显示尺寸。实验性功能，耗时随面积增加。",
                            scalePercent / 100.0f);

        static const char* dsNames[] = { "FSR1", "Bicubic", "Catmull-Rom", "Lanczos2",
                                         "Lanczos3", "Kaiser2", "Kaiser3", "MAGIC" };
        int ds = (int) config->DlssNrScalingDownscaler.value_or_default();
        if (ds < 0 || ds >= IM_ARRAYSIZE(dsNames))
            ds = (int) Scaler::Lanczos3;

        if (ImGui::Combo("Downscaler (NR)", &ds, dsNames, IM_ARRAYSIZE(dsNames)))
            config->DlssNrScalingDownscaler = (Scaler) ds;

        HelpMarker("把超采样结果缩回显示尺寸，减少噪声。Lanczos3 和 Kaiser3 保留更多细节，双三次与 Catmull-Rom 可减轻振铃。此滤镜与输出缩放中的降采样滤镜独立，两者可以同时使用不同设置。");
    }

    // Meaningful only when the model runs BELOW the frame's size. At 100% -- and above, where
    // supersampling composites its down-legged answer at native -- the residual collapses to the
    // model's own picture and the two modes are identical, so the control says so by going grey.
    {
        const bool reduced = config->DlssNrWorkingScale.value_or_default() < 0.999f && !preSrOn;

        if (!reduced)
            ImGui::BeginDisabled();

        static const char* enlargeNames[] = { "Classic", "Matched residual" };
        int enlarge = config->DlssNrTransfer.value_or_default() == 1 ? 1 : 0;

        if (ImGui::Combo("Enlargement", &enlarge, enlargeNames, IM_ARRAYSIZE(enlargeNames)))
            config->DlssNrTransfer = (uint32_t) enlarge;

        bool jbu = config->DlssNrJbuUpsample.value_or_default();

        if (ImGui::Checkbox("Edge-aware enlargement", &jbu))
            config->DlssNrJbuUpsample = jbu;

        if (!reduced)
            ImGui::EndDisabled();

        HelpMarker("用于将低分辨率模型结果放大。经典模式直接与全尺寸画面合成，可能把缩小产生的模糊当作亮度变化。匹配残差仅放大模型产生的差异。\n边缘感知放大使用全尺寸画面引导联合双边上采样，减少树叶、发丝等边缘的外溢。源自 hhkbble 的多遍方案和本分支。\n比例达到 100% 或更高时以及超分前模式下无效。");

        if (reduced && jbu)
        {
            float sigma = config->DlssNrJbuSigma.value_or_default();

            if (ImGui::SliderFloat("Edge sensitivity", &sigma, 0.01f, 0.5f, "%.3f", ImGuiSliderFlags_Logarithmic))
                config->DlssNrJbuSigma = std::clamp(sigma, 0.005f, 1.0f);

            HelpMarker("像素差异超过此值时不再共享模型效果。越低边缘越清晰，过低会使细纹理呈块状。");
        }
    }

    const bool cacheForAsync = config->DlssNrCacheEnabled.value_or_default();

    if (!cacheForAsync)
        ImGui::TextDisabled("The two below need the edit cache (Quick setup).");

    ImGui::BeginDisabled(!cacheForAsync);

    bool async = config->DlssNrCacheAsync.value_or_default();

    if (ImGui::Checkbox("Model in the background (async compute)", &async))
        config->DlssNrCacheAsync = async;

    if (async)
    {
        const auto as = DlssNr::GetCacheStatus();
        ImGui::SameLine();

        if (as.asyncOn && as.asyncModelMs > 0.0)
            ImGui::TextDisabled("（并行运行中，模型耗时 %.2f 毫秒）", as.asyncModelMs);
        else if (as.asyncOn)
            ImGui::TextDisabled("(running)");
        else if (as.asyncWhy != nullptr && as.asyncWhy[0] != 0)
            ImGui::TextDisabled("（未运行，%s）", ChineseText(as.asyncWhy));
    }

    HelpMarker("模型在独立 GPU 队列与游戏下一帧并行运行，两帧后按运动补偿应用结果，降低单帧峰值。至少间隔 3 帧，延后两帧的结果也会经过抗重影检查。\n长间隔收益更大。《控制》在 RTX 4070 上间隔 8 帧时帧时间波动减半，1% 低帧提升约 14%，间隔 3 帧无收益。\n仅限超分后、单遍、分辨率不超过 100%。切换会重建模型，暂停一帧。");

    bool fgSync = config->DlssNrFGSync.value_or_default();

    if (ImGui::Checkbox("Pace frame generation over the model's cycle (experimental)", &fgSync))
        config->DlssNrFGSync = fgSync;

    HelpMarker("通过 OptiScaler 使用 FSR FG 或 XeFG 时，模型运行帧较慢。开启后按模型周期内的平均耗时安排生成帧，使间隔均匀，无额外开销。未启用帧生成时无效。");

    ImGui::EndDisabled();
}

// Image stability: what keeps the carried edit from flickering, pulsing or popping.
static void GroupStability(Config* config)
{
    if (CacheNeeded(config))
        return;

    const bool preSrOn = config->DlssNrPreSr.value_or_default();

    // Before the upscaler these two stand aside (see DlssNrEditCache_Dx12::BeginFrame): each
    // model answer belongs to one jitter, and blending answers blurs the detail the upscaler
    // would otherwise accumulate properly. Greyed rather than hidden, so the reason is visible.
    if (preSrOn)
    {
        ImGui::TextDisabled("Before the upscaler, the upscaler's own accumulation smooths the model's");
        ImGui::TextDisabled("updates: the two settings below stand aside (blending answers made for");
        ImGui::TextDisabled("different camera jitters would blur the detail).");
        ImGui::BeginDisabled();
    }

    bool crossfade = config->DlssNrCacheCrossfade.value_or_default();

    if (ImGui::Checkbox("Smooth model updates", &crossfade))
        config->DlssNrCacheCrossfade = crossfade;

    HelpMarker("在两次运行间平滑过渡，到下次运行时完整呈现上一次结果。避免长间隔下远景在更新瞬间闪烁。实测间隔 3 帧时闪烁减少 48%，5 帧时减少 68%。不做平均，不会削弱最终效果。");

    if (crossfade)
    {
        ScopedIndent softIndent {};
        bool softRefresh = config->DlssNrCacheSoftRefresh.value_or_default();

        if (ImGui::Checkbox("Soft refresh", &softRefresh))
            config->DlssNrCacheSoftRefresh = softRefresh;

        HelpMarker("随风纸张、碎屑、手部等缺少运动矢量的物体很难复用细节。模型更新帧会突然出现完整效果，下一帧又只剩区域光照，造成闪烁。开启后从屏幕上的现有画面平滑过渡。");
    }

    float temporal = config->DlssNrCacheTemporal.value_or_default();

    if (ImGui::SliderFloat("Temporal stability", &temporal, 0.0f, 0.9f, temporal <= 0.0f ? "关闭" : "%.2f"))
        config->DlssNrCacheTemporal = std::clamp(temporal, 0.0f, 0.9f);

    if (preSrOn)
        ImGui::EndDisabled();

    HelpMarker("类似 TAA，按运动矢量对齐上一帧后，仅在当前帧邻域范围内混合，减少闪烁、暗斑和游动细节，新内容立即通过。\n开启帧生成时，真实帧之间的闪烁可能变成插值帧重影。0 为关闭，建议从 0.5 开始。越高越稳定，响应也越慢。");

    float lowTemporal = config->DlssNrCacheLowTemporal.value_or_default();

    if (ImGui::SliderFloat("Luminance stability (OLED)", &lowTemporal, 0.0f, 0.95f,
                           lowTemporal <= 0.0f ? "关闭" : "%.2f"))
        config->DlssNrCacheLowTemporal = std::clamp(lowTemporal, 0.0f, 0.95f);

    HelpMarker("模型有时会反复调整整片区域的明暗，单像素检查难以发现，在 OLED 暗部尤为明显。此项独立平滑区域光照，实测波动减少 35%。达到三分之一档的真实光照变化会立即通过。0 为关闭，越高越稳定。");

    bool antiPop = config->DlssNrCacheAntiPop.value_or_default();

    if (ImGui::Checkbox("Smooth light pop-in", &antiPop))
        config->DlssNrCacheAntiPop = antiPop;

    HelpMarker("光源进入视野时，模型可能突然改变整幅画面的色调，连远处墙壁和地面也会跳变。原图不变的区域按下方速率渐变。开灯、切换镜头或进入新区域等真实变化仍立即生效。");

    if (antiPop)
    {
        ScopedIndent popIndent {};
        float rate = config->DlssNrCacheAntiPopRate.value_or_default();

        if (ImGui::SliderFloat("Fade speed", &rate, 0.25f, 8.0f, "%.2f 档/秒", ImGuiSliderFlags_Logarithmic))
            config->DlssNrCacheAntiPopRate = std::clamp(rate, 0.1f, 20.0f);

        HelpMarker("控制延迟的亮度变化生效速度。降低可减轻光照突变和每次模型更新时的亮度跳变。");
    }

    float stabilize = config->DlssNrCacheStabilize.value_or_default();

    if (ImGui::SliderFloat("Anti-flicker", &stabilize, 0.0f, 2.0f, stabilize <= 0.0f ? "关闭" : "%.2f 档"))
        config->DlssNrCacheStabilize = std::clamp(stabilize, 0.0f, 4.0f);

    HelpMarker("每次模型运行时，同一表面的像素亮度变化不能超过此值。可保留小幅细节变化并抑制暗斑跳变。越低越稳定，过低时开灯等真实变化可能延后数帧。0 为关闭。");

    bool noiseAware = config->DlssNrCacheNoiseAware.value_or_default();

    if (ImGui::Checkbox("Noise-aware checks", &noiseAware))
        config->DlssNrCacheNoiseAware = noiseAware;

    HelpMarker("路径追踪和光线重建的阴影噪声可能导致颜色检查逐帧失败，使复用帧的细节变暗，细小阴影闪烁，抗闪烁也会反复开关。开启后改用邻域比较，并柔和地限制亮度。");

    bool despeckle = config->DlssNrCacheDespeckle.value_or_default();

    if (ImGui::Checkbox("Despeckle", &despeckle))
        config->DlssNrCacheDespeckle = despeckle;

    HelpMarker("使用周围八个像素限制模型的新效果。孤立暗点往往比所有邻居都暗，会被抑制。真实边缘一侧有相近像素支持，因而能保留轮廓。");
}

// Anti-ghosting: what drops a carried edit the frame no longer matches.
static void GroupAntiGhost(Config* config)
{
    if (CacheNeeded(config))
        return;

    const bool preSrOn = config->DlssNrPreSr.value_or_default();
    const bool crossfade = config->DlssNrCacheCrossfade.value_or_default();

    const auto gs = DlssNr::GetCacheStatus();

    if (gs.historyValid && gs.refreshes + gs.cached > 0)
        ImGui::TextDisabled("模型每 %u 帧运行，视角 %.1f 像素/帧，指纹拒绝率 %.1f%%",
                            gs.intervalNow, gs.speed, 100.0f * gs.printRejected);

    bool fingerprint = config->DlssNrCacheFingerprint.value_or_default();

    if (ImGui::Checkbox("Fingerprint check", &fingerprint))
        config->DlssNrCacheFingerprint = fingerprint;

    HelpMarker("随效果保存模型运行时的亮度和颜色，逐帧对照当前邻域，允许锯齿和亚像素偏移。阴影移动、碎屑或遮挡造成的不匹配会使缓存失效，直至模型下次运行。\n相比只检查相邻两帧，这种方式能识别逐帧缓慢漂移。实测间隔 8 帧时最严重的拖影减轻 26%～60%。");

    if (fingerprint)
    {
        ScopedIndent printIndent {};

        bool context = config->DlssNrCacheContext.value_or_default();

        if (ImGui::Checkbox("Include the surroundings", &context))
            config->DlssNrCacheContext = context;

        HelpMarker("同时比较约十像素宽的邻域。物体移开后地面本身可能没变，周围环境却变了，模型赋予的光照也应更新。");

        float tol = config->DlssNrCacheFingerprintTolerance.value_or_default();

        if (ImGui::SliderFloat("Fingerprint tolerance", &tol, 0.05f, 1.0f, "%.2f 档",
                               ImGuiSliderFlags_Logarithmic))
            config->DlssNrCacheFingerprintTolerance = std::clamp(tol, 0.02f, 4.0f);

        HelpMarker("当前帧超出邻域范围达到此值时开始降低缓存可信度，达到两倍时弃用。");

    }

    bool fill = config->DlssNrCacheSurfaceFill.value_or_default();

    if (ImGui::Checkbox("Fill from the same surface only", &fill))
        config->DlssNrCacheSurfaceFill = fill;

    HelpMarker("在所有尺度上仅向深度和亮度相近的表面借用低频效果，以免把墙面效果套到前景角色上。附近无相似像素时，等到模型下次运行再应用。");

    if (preSrOn || !crossfade)
        ImGui::BeginDisabled();

    int xfFrames = (int) config->DlssNrCacheCrossfadeFrames.value_or_default();

    if (ImGui::SliderInt("Smooth updates over", &xfFrames, 0, 8,
                         xfFrames == 0 ? "the whole interval" : "%d 帧"))
        config->DlssNrCacheCrossfadeFrames = (uint32_t) std::clamp(xfFrames, 0, 16);

    if (preSrOn || !crossfade)
        ImGui::EndDisabled();

    HelpMarker("在指定帧数内逐步过渡到模型的新结果。");

    bool guided = config->DlssNrCacheGuided.value_or_default();

    if (ImGui::Checkbox("Guided filter", &guided))
        config->DlssNrCacheGuided = guided;

    HelpMarker("在复用帧中以当前画面为引导，分区域重建效果。已移走物体的轮廓失去图像支持后会消失。混合量取决于累计运动，静止时不变。与指纹检查叠加时实测还原度略有下降，默认关闭。");

    if (guided)
    {
        ScopedIndent guidedIndent {};
        float strength = config->DlssNrCacheGuidedStrength.value_or_default();

        if (ImGui::SliderFloat("Guided strength", &strength, 0.0f, 1.0f, "%.2f"))
            config->DlssNrCacheGuidedStrength = std::clamp(strength, 0.0f, 1.0f);
    }

    bool aging = config->DlssNrCacheAging.value_or_default();

    if (ImGui::Checkbox("Aging", &aging))
        config->DlssNrCacheAging = aging;

    HelpMarker("根据运动量逐渐淡化复用细节，减少过时细节造成的重影。");

    if (aging)
    {
        ScopedIndent agingIndent {};
        float halfLife = config->DlssNrCacheAgeHalfLife.value_or_default();

        if (ImGui::SliderFloat("Half-life", &halfLife, 1.0f, 32.0f, "运动 %.1f 帧",
                               ImGuiSliderFlags_Logarithmic))
            config->DlssNrCacheAgeHalfLife = std::clamp(halfLife, 0.5f, 64.0f);

        bool neutral = config->DlssNrCacheAgeNeutral.value_or_default();

        if (ImGui::Checkbox("Fade the whole edit", &neutral))
            config->DlssNrCacheAgeNeutral = neutral;

        HelpMarker("同时淡化光照与细节，逐渐恢复原图。");
    }
}

// Model cadence: how often the model runs as the camera moves or stands still.
static void GroupCadence(Config* config)
{
    if (CacheNeeded(config))
        return;

    const bool adaptive = config->DlssNrCacheAdaptive.value_or_default();

    if (!adaptive)
        ImGui::TextDisabled("Needs Adapt to motion (Quick setup).");

    if (!adaptive)
        ImGui::BeginDisabled();

    bool bySpeed = config->DlssNrCacheAdaptiveSpeed.value_or_default();

    if (ImGui::Checkbox("Follow the camera's speed", &bySpeed))
        config->DlssNrCacheAdaptiveSpeed = bySpeed;

    HelpMarker("开启运动自适应时，普通移动沿用设定间隔，速度越快越早运行，直至下方最短间隔。缓存失效面积达到快速运动阈值时会立即更新。静止时最长每 8 帧一次。关闭后按三档频率运行。");

    if (bySpeed)
    {
        ScopedIndent speedIndent {};
        int minimum = (int) config->DlssNrCacheAdaptiveMin.value_or_default();

        if (ImGui::SliderInt("Shortest interval", &minimum, 1, 8))
            config->DlssNrCacheAdaptiveMin = (uint32_t) std::clamp(minimum, 1, 16);

        HelpMarker("设为 1 时允许模型在快速运动时逐帧运行，达到原版效果。");

        float priority = config->DlssNrCacheMotionPriority.value_or_default();

        if (ImGui::SliderFloat("Motion priority", &priority, 0.0f, 1.0f,
                               priority <= 0.0f ? "关闭" : "%.2f"))
            config->DlssNrCacheMotionPriority = std::clamp(priority, 0.0f, 1.0f);

        HelpMarker("数值越高，视角开始移动后模型越快更新，最快达到上方最短间隔。静止或缓慢移动时仍保持长间隔。例如间隔设为 8、优先级为 1、最短间隔为 1～2，可在运动时接近原版效果，静止时享受长间隔的低开销。《控制》实测间隔 8 帧保留约 89% 效果，2 帧约 94%。");

        float budget = config->DlssNrCacheBudgetMs.value_or_default();

        if (ImGui::SliderFloat("GPU budget", &budget, 0.0f, 12.0f, budget <= 0.0f ? "关闭" : "%.1f 毫秒"))
            config->DlssNrCacheBudgetMs = std::clamp(budget, 0.0f, 100.0f);

        HelpMarker("允许 DLSS 5 平均每帧占用的最大时间。根据运行和跳过模型时的实测成本限制最短间隔，运动优先级决定如何把预算分给动态画面。默认关闭。");

        int stillMax = (int) config->DlssNrCacheStillMax.value_or_default();

        if (ImGui::SliderInt("Longest interval standing still", &stillMax, 4, 16))
            config->DlssNrCacheStillMax = (uint32_t) std::clamp(stillMax, 4, 16);

        HelpMarker("对话、瞄准或站立等视角静止时不易重影，可延长间隔。设为 8 与原来相同。");

        bool stillHold = config->DlssNrCacheStillHold.value_or_default();

        if (ImGui::Checkbox("Hold the still interval", &stillHold))
            config->DlssNrCacheStillHold = stillHold;

        HelpMarker("角色呼吸或纸屑飘动可能反复触发阈值。开启后需达到进入静止状态时三倍的速度才恢复移动频率。关闭则使用单一阈值。《控制》均衡模式静止时，关闭后模型运行帧占比从 25% 增至 44%。");
    }

    if (!adaptive)
        ImGui::EndDisabled();
}

// Model tuning: the model's own controls, read when it is built.
static void GroupModel(Config* config)
{
    ImGui::TextUnformatted("Read when the model is built, so a change rebuilds it after a moment.");

    static const char* nrPresetNames[] = { "Default", "Preset 1", "Preset 2", "Preset 3" };
    int preset = (int) config->DlssNrPreset.value_or_default();
    if (ImGui::Combo("Model preset", &preset, nrPresetNames, IM_ARRAYSIZE(nrPresetNames)))
        config->DlssNrPreset = (uint32_t) preset;

    HelpMarker("默认由模型自行选择。这里的编号与超分辨率或光线重建预设含义不同。");

    DeferredSlider("Intensity", &config->DlssNrIntensity, 0.0f, 2.0f, 1.0f);

    HelpMarker("模型内部的效果强度，与输出混合时的细节强度分开控制。");

    DeferredSlider("Local structure", &config->DlssNrLocalStructure, 0.0f, 2.0f, 1.0f);

    DeferredSlider("Local tone", &config->DlssNrLocalTone, 0.0f, 2.0f, 1.0f);


    DeferredSlider("Skin structure", &config->DlssNrSkinStructure, -1.0f, 2.0f, -1.0f);

    HelpMarker("-1 为模型默认值，沿用局部结构设置，并非零强度。设为 0 或以上可单独调节皮肤。");

    bool autoMask = config->DlssNrAutoMask.value_or_default();
    if (ImGui::Checkbox("Auto skin mask", &autoMask))
        config->DlssNrAutoMask = autoMask;

    HelpMarker("由模型自动识别皮肤区域。");
}

// Colour and white point: how the frame is mapped for the model, and how its answer comes back.
static void GroupColour(Config* config)
{
    ImGui::TextDisabled("模型使用经过 sRGB 编码的最终画面训练。下列选项将超分输出的线性、无上限亮度映射到模型可识别的范围。若游戏标记为已完成色调映射，则直接传递画面，以下选项无效。");

    {
    // Logarithmic, because the useful range is not linear. A quarter to 240: the low end because
    // a frame the game already tone mapped wants roughly 1, the high end because there is no
    // principled ceiling -- this is a divisor on an open-ended linear buffer, and how far up a
    // given game needs to go is a property of that game's exposure, not of anything we can bound.
    // One tester was still improving at 100. A linear slider over that span would spend nine
    // tenths of its travel on values nobody needs and never reach the ones they do.
    // One dropdown, because there is one answer.
    //
    // This was two checkboxes that could both be on, and every attempt to stop that was a patch
    // on a shape that should not have existed. Greying deadlocked -- each disabled the other, so
    // once both were set the only way out was a button the notice never mentioned. Clearing
    // worked but silently undid a setting somebody had made. Both were ways to stop an illegal
    // state being REACHED; a single choice cannot reach it, because there is only one value to
    // be in.
    //
    // Each option also says whether it can actually do anything in THIS game, in colour, so the
    // choice is made on what is available rather than on what sounds best.
    {
        const auto ex = DlssNr::GameExposureStatus();
        const bool vk = DlssNr::IsRunningVk();
        const bool haveExposure = vk ? DlssNr::ExposureOfferedVk() : ex.everOffered;

        const float anchorNow = DlssNr::ExposureScan::BestValue();
        const bool haveAnchor = !DlssNr::ExposureScan::Anchors().empty();

        static const char* sourceNames[] = { "Paper white only", "The game's own exposure",
                                             "A buffer the scan found", "Automatic (measured from the frame)" };

        int source = (int) config->DlssNrWhitePointSource.value_or_default();

        if (source < 0 || source > 3)
            source = 0;

        if (ImGui::Combo("White point from", &source, sourceNames, IM_ARRAYSIZE(sourceNames)))
        {
            config->DlssNrWhitePointSource = (uint32_t) source;

            // Nothing else to set. The scan asks the source whether it is wanted, so choosing
            // it here is the whole of switching it on -- there is no second flag to keep in
            // step, and so no way for the two to disagree.
        }

        HelpMarker("选择归一化画面亮度的除数。\n仅纸白使用固定滑块，适合曝光恒定的游戏，难以同时适应洞穴和户外。\n游戏曝光读取游戏传入超分的纹理，不受本处理影响，优先推荐，但部分游戏不提供。\n扫描缓冲区适合自行计算但未传出曝光的游戏。候选值按形状推测，比例可能不同，如 GTA V。需设定锚点校正并复查。");

        // Availability, in colour, for the option currently chosen.
        if (source == 3 && !vk)
        {
            bool follow = config->DlssNrAutoFollowsGameExposure.value_or_default();

            if (ImGui::Checkbox("Follow the game's exposure when it gives one", &follow))
                config->DlssNrAutoFollowsGameExposure = follow;

            HelpMarker("部分游戏会自动适应室内外明暗并向超分提供曝光。再次测量可能导致亮度波动，例如 HDR 下的《荒野大镖客：救赎 2》。开启后优先采用游戏曝光，未提供时仍测量画面。关闭后始终测量画面。");
        }

        if (source == 3 && ex.autoFollowing && ex.exposure > 1e-6f)
        {
            const float trim = std::clamp(config->DlssNrWhitePointTrim.value_or_default(), 0.25f, 4.0f);
            ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                               "跟随游戏曝光 %.4f → 白点 %.2f", ex.exposure,
                               ex.preExposure / ex.exposure * trim);
        }
        else if (source == 3)
        {
            const float wp = DlssNr::AutoWhitePoint();

            if (wp > 0.0f)
                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                   "场景平均值 → 白点 %.2f（目标 %.2f）", wp,
                                   DlssNr::AutoWhiteMeasured());
            else
                ImGui::TextDisabled("Measuring the scene...");
        }
        else if (source == 1)
        {
            if (!vk && ex.seenFrames == 0)
                ImGui::TextDisabled("Waiting for a frame...");
            else if (!haveExposure)
                ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                   "This game supplies no exposure -- paper white is in use. Try "
                                   "the scan instead.");
            else if (!vk && ex.unreliable)
                ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                   "游戏提供的曝光值跳变数千倍，已忽略并改用纸白。");
            else if (vk)
                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                   "This game supplies an exposure and it is being read.");
            else if (ex.exposure > 1e-6f)
            {
                const float trim =
                    std::clamp(config->DlssNrWhitePointTrim.value_or_default(), 0.25f, 4.0f);
                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                   "游戏曝光 %.4f → 白点 %.2f%s", ex.exposure,
                                   ex.preExposure / ex.exposure * trim,
                                   ex.offeredNow ? "" : "（本帧缺失，沿用上次值）");
            }
            else
                ImGui::TextDisabled("Reading the exposure...");
        }
        else if (source == 2)
        {
            // "Nothing found" and "found several, none of them moving" are different states,
            // and this said the first for both. In GTA V the log carried eight candidates while
            // the panel claimed there were none, which reads as the scan being broken when what
            // it actually needs is for the light to change.
            if (anchorNow <= 0.0f)
            {
                const unsigned int watching = (unsigned int) DlssNr::ExposureScan::Report().size();

                if (watching == 0)
                    ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                       "Nothing in this game is shaped like an exposure.");
                else
                    ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                       "正在监测 %u 项，暂未变化。请在明暗区域间移动。",
                                       watching);
            }
            else if (!haveAnchor)
                ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                   "已找到候选值。请调节下方纸白至画面正常，再设定锚点。");
            // Once anchored, the scan -> white point readout sits above the sliders below; it is
            // not repeated up here.
        }
        else if (haveExposure)
        {
            ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                               "This game supplies an exposure -- the option above would use it.");
        }
    }






    // A measured suggestion for paper white used to sit here and has been withdrawn.
    //
    // It took the 90th percentile of per-tile peak luminance from the untouched frame, which is a
    // statement about scene content rather than about the buffer's scale. In Nioh 3, where the
    // right answer is about 240, it offered 8 -- because most tiles are shadow and the percentile
    // sits wherever most tiles are. The guard meant to catch that compared each tile against the
    // frame's own brightest, which is scale-free and therefore passes on a black screen: the same
    // relative-threshold mistake the white point meter was removed for, made a second time.
    //
    // A wrong number offered confidently is worse than no number, so nothing is offered. What
    // replaces it has to be a measurement of the game's own exposure rather than of its scenery:
    // the exposure texture where a game supplies one, and otherwise the ratio between the
    // scene-referred buffer and the finished frame, which is that exposure by definition.

    // Two controls, not one control with two meanings.
    //
    // These are different quantities. The manual path wants an absolute divisor on an open-ended
    // linear buffer -- Nioh 3 needs about 240 -- and the exposure path wants a multiplier on a
    // number the game already supplied, where 1 is correct and anything far from it says the read
    // is wrong rather than that somebody prefers it.
    //
    // They used to share one stored value, narrowed to 0.25..4 when the toggle was on. That kept
    // a ruinous value unreachable but left two worse problems: moving the slider in one mode
    // silently destroyed the number found in the other, and there was no way back to "just take
    // the game's answer" short of knowing that the number for it was 1. Separate values fix both.
    // Switching modes is now non-destructive in both directions.
    // The trim belongs to both automatic sources, since both end in "the game's number times a
    // little". Only the manual source gets the absolute slider.
    // One slider per source, each remembering its own number.
    //
    // A trim on the game's exposure and a trim on a buffer the scan found are trims on different
    // things, and a value found against one means nothing against the other. Sharing them meant
    // changing source silently carried a number across, so a picture that had been tuned came
    // back wrong for a reason nothing on screen explained.
    //
    // The scan before it is anchored is the exception, and it has to be: anchoring captures an
    // absolute white point, so there must be an absolute slider to set. Showing a trim there
    // asked people to "set paper white below" next to a control that was not paper white.
    const int wpSource = (int) config->DlssNrWhitePointSource.value_or_default();

    // Which anchor row the paper-white slider edits, or -1 for the live unanchored point. Menu-
    // local and not persisted; the anchor block below sets it when a row is clicked. Declared
    // here because both the slider (this block) and the table (below) read it in the same frame.
    static int selectedAnchor = -1;
    auto anchors = DlssNr::ExposureScan::Anchors();
    if (selectedAnchor >= (int) anchors.size())
        selectedAnchor = -1;

    if (wpSource == 2)
    {
        const bool editingRow = selectedAnchor >= 0 && selectedAnchor < (int) anchors.size();

        // The single scan -> white point readout, above the sliders it explains.
        if (!anchors.empty())
        {
            const float liveScan = DlssNr::ExposureScan::BestValue();

            if (liveScan > 0.0f)
            {
                const float w = DlssNr::ExposureScan::AnchoredWhitePoint(
                    liveScan, config->DlssNrScanInverted.value_or_default(),
                    config->DlssNrScanTrim.value_or_default());

                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                   "扫描值 %.5f → 白点 %.2f（%u 个校准点%s）", liveScan, w,
                                   (unsigned) anchors.size(), anchors.size() == 1 ? "" : "");
            }
        }

        // Paper white shows only when there is a point to set: before the first anchor, or when a
        // row is selected to edit. Once points exist and none is selected, the white point is fixed
        // by the anchors and only the trim adjusts the live picture -- so the trim takes the
        // slider's place, the same shape as the game-exposure source.
        const bool showPaperWhite = anchors.empty() || editingRow;

        if (showPaperWhite)
        {
            float pw = editingRow ? anchors[selectedAnchor].white
                                  : config->DlssNrWhitePointScale.value_or_default();

            char lbl[48];
            if (editingRow)
                snprintf(lbl, sizeof(lbl), "Paper white (editing point %d)", selectedAnchor + 1);
            else
                snprintf(lbl, sizeof(lbl), "Paper white");

            if (ImGui::SliderFloat(lbl, &pw, 0.25f, 2000.0f, "%.2fx", ImGuiSliderFlags_Logarithmic))
            {
                if (editingRow)
                {
                    DlssNr::ExposureScan::AnchorSetWhite(selectedAnchor, pw);
                    config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                }
                else
                    config->DlssNrWhitePointScale = pw;
            }

            HelpMarker("选中校准点时调整该点的白点，否则设定下一次锚定的值。调好画面后设锚点，再换到明暗差异大的区域重复一次，可校正两点间的关系。点击下方行可修改该点，再次点击取消。");
        }

        // The trim multiplies the interpolated result, and in the steady state it is the control
        // that stands in for paper white: adjust it until the picture looks right in the current
        // light, then Anchor bakes that trimmed value into a new point and resets the trim to 1.
        if (!anchors.empty())
        {
            float trim = config->DlssNrScanTrim.value_or_default();

            if (ImGui::SliderFloat("Trim (x the scan)", &trim, 0.25f, 4.0f, "%.2fx",
                                   ImGuiSliderFlags_Logarithmic))
                config->DlssNrScanTrim = std::clamp(trim, 0.25f, 4.0f);

            ImGui::SameLine();

            if (ImGui::SmallButton("Reset##scantrim"))
                config->DlssNrScanTrim = 1.0f;

            HelpMarker("调整扫描所得白点的倍率。先调至当前光照下画面正常，再点击“在此设锚点”。校准点会保存微调后的值，倍率恢复为 1。");
        }
    }
    else if (wpSource == 3)
    {
        float trim = config->DlssNrWhitePointTrim.value_or_default();

        if (ImGui::SliderFloat("Trim (x the measured scene)", &trim, 0.25f, 4.0f, "%.2fx",
                               ImGuiSliderFlags_Logarithmic))
            config->DlssNrWhitePointTrim = std::clamp(trim, 0.25f, 4.0f);

        ImGui::SameLine();

        if (ImGui::SmallButton("Reset##autotrim"))
            config->DlssNrWhitePointTrim = 1.0f;

        HelpMarker("以神经渲染前的画面平均亮度确定白点，用约半秒平滑适应室内外变化。固定白点若适合日光，可能让模型在室内看到过暗画面而产生闪烁斑点。\n倍率高于 1 时模型看到的画面更暗，可保留更多高光细节。低于 1 时更亮。");
    }
    else if (wpSource == 1)
    {
        const bool ofScan = false;

        float trim = ofScan ? config->DlssNrScanTrim.value_or_default()
                            : config->DlssNrWhitePointTrim.value_or_default();

        if (ImGui::SliderFloat(ofScan ? "Trim (x the scan)" : "Trim (x the game's exposure)", &trim,
                               0.25f, 4.0f, "%.2fx", ImGuiSliderFlags_Logarithmic))
        {
            if (ofScan)
                config->DlssNrScanTrim = std::clamp(trim, 0.25f, 4.0f);
            else
                config->DlssNrWhitePointTrim = std::clamp(trim, 0.25f, 4.0f);
        }

        ImGui::SameLine();

        // Deliberately always present rather than greyed at 1. The point of it is that the safe
        // value is one click away without having to know what the safe value is.
        if (ImGui::SmallButton("Reset##wptrim"))
        {
            if (ofScan)
                config->DlssNrScanTrim = 1.0f;
            else
                config->DlssNrWhitePointTrim = 1.0f;
        }

        HelpMarker("1.00 倍原样采用游戏曝光，建议在 0.8～1.25 内微调。若必须调到 4 倍等极端值才能正常显示，请检查曝光来源是否正确。手动纸白另行保存，关闭上方选项后恢复。");
    }
    else
    {
        // Logarithmic, because the useful range is not linear. A quarter to 2000: the low end
        // because a frame the game already tone mapped wants roughly 1, the high end because
        // there is no principled ceiling -- this is a divisor on an open-ended linear buffer, and
        // how far up a given game needs to go is a property of that game's exposure rather than
        // of anything that can be bounded here. One tester was still improving at 100.
        float wpScale = config->DlssNrWhitePointScale.value_or_default();

        if (ImGui::SliderFloat("Paper white", &wpScale, 0.25f, 2000.0f, "%.2fx",
                               ImGuiSliderFlags_Logarithmic))
            config->DlssNrWhitePointScale = wpScale;

    HelpMarker("将画面送给模型前，亮度会除以此值。模型训练时白色为 1，而游戏的线性 HDR 缓冲区白色经常远高于 1。例如《怪物猎人：荒野》实测需调至 16 或更高才显出细节，户外还可能需要更高的值。\n\n过低时大多数像素进入高光压缩区，模型看到接近全白的画面，细节消失，只留下偏色。过高会使模型输入曝光不足，输出还原时误差又会被放大。逐渐调高至画质不再改善即可。\n\n此值直接指定白点，旧版按场景亮度估算再乘倍率的方式已移除。强度为零时输出仍与原图逐位相同。");
    }

    // Highlight guard, directly under the white point / trim -- it bounds the model's edit and
    // belongs with the exposure controls it works alongside.
    float maxRatio = config->DlssNrMaxRatio.value_or_default();
    if (ImGui::SliderFloat("Highlight guard", &maxRatio, 1.0f, 8.0f, "%.1fx"))
        config->DlssNrMaxRatio = maxRatio;

    ImGui::SameLine();
    if (ImGui::SmallButton("Reset##guard"))
        config->DlssNrMaxRatio = 2.0f;

    HelpMarker("限制亮度变化倍数。像素最多提亮至该倍数，最暗降至其倒数。2 倍通常能保留细节，避免条形灯变成一串彩色色块。只有亮区出现截断时才建议提高。");

    // Directly under the white point, because that is the number it moves and the number the
    // anchor captures. It used to sit under Inspect, a whole section away from the slider it
    // reads, which left "Anchor here" looking like a control for something else entirely.
    {
        // No checkbox here any more.
        //
        // The dropdown above says whether the scan is the white point's source, and that is
        // the only reason anybody using this would want it running. A second control could
        // only agree with the dropdown or contradict it, and both were on offer: it began as
        // a redundant question and became a way to switch off the thing the chosen source
        // depended on.
        //
        // The ini key survives as a developer override for the one case a user has no reason
        // to want -- running the scan in a game that supplies a REAL exposure, so the log can
        // compare the two. That is validation, and validation does not need a widget.
        //
        // Worth keeping written down, since the panel no longer says it: the scan matches
        // buffers by SHAPE, and shape is a weak filter. In GTA V -- a game that supplies a
        // real exposure, so the right answer sat visible beside it -- the best candidate was
        // a 1x1 R32_FLOAT that climbed in a straight line for seventeen minutes while the
        // true exposure held still. Their ratio moved 14x. That is an accumulator, not an
        // eye adaptation.

            // Only where it means something. The lamp reads the scan, so offering it beside a
            // white point that comes from the game's own exposure is offering a control that
            // cannot light up.
            bool meter = config->DlssNrScanMeter.value_or_default();

            if (config->DlssNrWhitePointSource.value_or_default() == 2 &&
                ImGui::Checkbox("Show the light meter on screen", &meter))
                config->DlssNrScanMeter = meter;

            HelpMarker("角落指示灯从红色（暗）渐变至绿色（亮），旁边显示读数。走进阴影时应变红，回到阳光下应变绿。若方向相反请调整反向选项。仅用于检查扫描是否跟随光照，不影响画面。");

        // Shown when the scan is actually running, whichever way it got switched on.
        if (DlssNr::ExposureScan::Scanning())
        {
            // Anchoring: one press, then it never needs touching again.
            //
            // The absolute white point cannot come out of a buffer whose units are unknown.
            // Every value AFTER the first can: only the ratio against the anchor is used, so
            // whatever the number means, it cancels. That is why this is a button and not a
            // measurement -- the one thing a person can supply that no amount of cleverness
            // can is "this looks right to me".
            int which = 0;
            float low = 0.0f, high = 0.0f;
            const float live = DlssNr::ExposureScan::BestValue(&which, &low, &high);

            const bool isSource = config->DlssNrWhitePointSource.value_or_default() == 2;

            // Anchor captures (currentScan, currentPaperWhite) and ADDS a row -- it does not
            // replace. One row is the old single-anchor ratio law; add a second in different
            // light and the white point is interpolated between the points, so it holds across
            // the whole range instead of only near one anchor. Greyed unless the scan is the
            // chosen source and it currently has a value to capture.
            ImGui::BeginDisabled(live <= 0.0f || !isSource);

            if (ImGui::Button("Anchor here"))
            {
                // What to capture. Before the first point, the paper white above (an absolute value
                // with the wide range a fresh game needs). After that, the EFFECTIVE white point the
                // picture is showing right now -- the interpolated value times the Trim the user just
                // dialed in -- so a second point in different light captures the trimmed look, not a
                // frozen paper white (which would make two equal whites and a flat, non-tracking
                // curve). The trim is reset afterwards: the new point, which the picture now passes
                // through exactly, must not be multiplied by it a second time.
                const float captureWhite =
                    anchors.empty()
                        ? std::max(0.01f, config->DlssNrWhitePointScale.value_or_default())
                        : std::max(0.01f, DlssNr::ExposureScan::AnchoredWhitePoint(
                                              live, config->DlssNrScanInverted.value_or_default(),
                                              config->DlssNrScanTrim.value_or_default()));

                if (DlssNr::ExposureScan::AnchorAdd(live, captureWhite))
                {
                    config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                    config->DlssNrScanTrim = 1.0f;
                    selectedAnchor = -1;
                }
            }

            ImGui::EndDisabled();

            HelpMarker("先调好纸白，再点击记录首个校准点，白点将按扫描值与该点的比例变化。换到明暗差异大的场景后用微调调好画面，再添加第二点以校正两点间的曲线。最多支持 8 点。校准表按游戏保存，可通过配置文件共享。");

            if (!isSource)
                ImGui::TextDisabled("(the scan is only watching -- the white point above comes "
                                    "from somewhere else)");

            if (!anchors.empty())
            {
                // The row nearest the live scan value (in log space) is the one driving the
                // picture right now; mark it so the user can see which calibration is in effect.
                int active = 0;
                float bestDist = 1e30f;
                const float liveLog = std::log(std::max(live, 1e-6f));

                for (size_t i = 0; i < anchors.size(); ++i)
                {
                    const float d =
                        std::fabs(std::log(std::max(anchors[i].scan, 1e-6f)) - liveLog);
                    if (d < bestDist)
                    {
                        bestDist = d;
                        active = (int) i;
                    }
                }

                for (size_t i = 0; i < anchors.size(); ++i)
                {
                    ImGui::PushID((int) i);

                    // Delete first, so its click is never swallowed by the row-wide Selectable.
                    if (ImGui::SmallButton("x"))
                    {
                        DlssNr::ExposureScan::AnchorRemove((int) i);
                        config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                        if (selectedAnchor == (int) i)
                            selectedAnchor = -1;
                        else if (selectedAnchor > (int) i)
                            --selectedAnchor;
                        ImGui::PopID();
                        continue;
                    }

                    ImGui::SameLine();

                    const bool sel = (int) i == selectedAnchor;
                    char row[96];
                    snprintf(row, sizeof(row), "%s scan %.4f  ->  white %.2f%s",
                             ((int) i == active && isSource) ? ">" : "  ", anchors[i].scan,
                             anchors[i].white, sel ? "   [editing]" : "");

                    // Click selects the row (slider edits it); click again deselects (slider
                    // returns to the live unanchored point).
                    if (ImGui::Selectable(row, sel))
                        selectedAnchor = sel ? -1 : (int) i;

                    ImGui::PopID();
                }

                ImGui::TextDisabled("点击一行后用上方滑块编辑，再次点击取消选择。");
            }

            // The direction flag only means anything with a single point; with two or more the
            // direction the white point moves is already fixed by the data.
            if (anchors.size() == 1)
            {
                bool inverted = config->DlssNrScanInverted.value_or_default();
                if (ImGui::Checkbox("The number runs the other way", &inverted))
                    config->DlssNrScanInverted = inverted;

                HelpMarker("若画面随光照变化的方向与预期相反，请切换此项。有些引擎存储曝光，有些存储倒数，仅靠缓冲区形状无法区分。在不同光照下添加第二个锚点后会自动判断并隐藏此项。");
            }

            // The scan -> white point readout is shown above the sliders now, not here.

            // Everything below is read-out rather than control: what the scan is looking at and
            // how to tell whether it found the right thing. Folded away because the two decisions
            // that matter -- anchor, and which way the number runs -- are above it.
            if (ImGui::TreeNode("Advanced"))
            {

                const auto found = DlssNr::ExposureScan::Report();
                const char* why = DlssNr::ExposureScan::Status();

                if (found.empty())
                {
                    ImGui::TextDisabled("%s", why != nullptr && why[0] != 0
                                                  ? why
                                                  : "nothing matched yet.");
                }
                else
                {
                    for (size_t i = 0; i < found.size(); ++i)
                    {
                        const auto& c = found[i];

                        if (c.reads == 0)
                        {
                            ImGui::TextDisabled("%zu. %s 尚未读取", i + 1, c.shape.c_str());
                            continue;
                        }

                        // Moving is the whole signal, so it is the thing that is coloured.
                        ImGui::TextColored(c.moves ? ImVec4(0.45f, 0.8f, 0.45f, 1.0f)
                                                   : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                                           "%zu. %s = %.5f（范围 %.5f～%.5f）%s", i + 1,
                                           c.shape.c_str(), c.latest, c.lowest, c.highest,
                                           c.moves ? "MOVES" : "flat so far");
                    }

                    ImGui::TextDisabled("Walk from shade into daylight. A real exposure moves.");
                    ImGui::TextDisabled("One that only ever climbs is a counter, not an exposure.");
                }

                ImGui::TreePop();
            }
        }
    }


    }

    // Experimental. 0 off (soft knee), 1 Neutwo + our composition, 2 Neutwo + pure-inverse replace,
    // 3 hybrid+composed, 4 hybrid+replace (identity midtones + unclipped highlights). Always shown.
    static const char* reversibleNames[] = { "Off (soft knee)", "Neutwo proxy + composed",
                                             "Neutwo proxy + replace", "Hybrid proxy + composed",
                                             "Hybrid proxy + replace" };
    int reversible = (int) config->DlssNrReversibleMode.value_or_default();
    if (reversible < 0 || reversible > 4)
        reversible = 0;
    if (ImGui::Combo("Reversible proxy (experimental)", &reversible, reversibleNames,
                     IM_ARRAYSIZE(reversibleNames)))
        config->DlssNrReversibleMode = (uint32_t) reversible;

    HelpMarker("设置模型输入和输出还原方式。\n关闭为默认值，柔和压缩高光，适合柔光场景，但强光下会损失细节。\nNeutwo 合成保留高光，应用细节、色彩和保护设置，但也压缩中间调，切换后请复查纸白。\n推荐混合合成，仅压缩高光，保留中间调，几乎不影响纸白。\n替换模式直接逆变换模型输出，跳过保护、调色与强度设置。暗处细节丰富，移动时亮光可能闪烁，适合对照。\n混合替换保留中间调，闪烁仅限强高光区，兼顾细节和稳定性。");
}

// Benchmark: vanilla against optimised, with captures and a report.
static void GroupBenchmark(Config* config)
{
    {
        static bool includeOff = true;
        static bool includeOther = true;
        static bool includeStyles = false;
        static bool includePasses = false;
        static bool captures = true;
        const auto bs = DlssNr::GetBenchmarkStatus();

        if (!bs.active)
        {
            if (ImGui::Button("Run the benchmark"))
                DlssNr::StartBenchmark(includeOff, includeOther, captures, includeStyles, includePasses);

            ImGui::SameLine();
            ImGui::Checkbox("NR off too", &includeOff);
            ImGui::SameLine();
            ImGui::Checkbox(config->DlssNrPreSr.value_or_default() ? "After-upscaler too" : "Pre-SR too",
                            &includeOther);
            ImGui::SameLine();
            ImGui::Checkbox("Captures", &captures);

            ImGui::Checkbox("The 3 styles", &includeStyles);
            ImGui::SameLine();
            ImGui::Checkbox(config->DlssNrPasses.value_or_default() > 1 ? "1 pass too" : "2 passes too", &includePasses);
        }
        else
        {
            if (bs.capturing)
                ImGui::Text("步骤 %d/%d：%s，正在采集", bs.step + 1, bs.steps, ChineseText(DlssNr::BenchmarkPhaseName(bs.phase)));
            else
                ImGui::Text("步骤 %d/%d：%s %s（%.0f%%）", bs.step + 1, bs.steps,
                            ChineseText(DlssNr::BenchmarkPhaseName(bs.phase)), bs.warmingUp ? "正在预热" : "",
                            100.0f * bs.phaseProgress);

            ImGui::SameLine();

            if (ImGui::SmallButton("Cancel##bench"))
                DlssNr::CancelBenchmark();
        }

        HelpMarker("依次测试关闭神经渲染、原版逐帧、当前设置及切换超分前后位置的结果。每项预热 3 秒、测量 8 秒，再截图并统计 10 帧内的闪烁。\n请关闭菜单，保持视角静止。测试只统计真实渲染帧。最新对比报告保存在 OptiScaler 旁的 dlssnr-benchmark.html。");

        const auto& vanilla = bs.results[1];

        if (ImGui::BeginTable("dlssnr-bench", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit))
        {
            ImGui::TableSetupColumn("Mode");
            ImGui::TableSetupColumn("FPS");
            ImGui::TableSetupColumn("1% low");
            ImGui::TableSetupColumn("NR pass");
            ImGui::TableSetupColumn("vs vanilla");
            ImGui::TableSetupColumn("Flicker");
            ImGui::TableHeadersRow();

            for (int p = 0; p < DlssNr::kBenchmarkPhases; ++p)
            {
                const auto& r = bs.results[p];

                if (!r.valid)
                    continue;

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(DlssNr::BenchmarkPhaseName(p));
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", r.fps);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", r.low1);
                ImGui::TableNextColumn();
                ImGui::Text(p == 0 ? "-" : "%.2f 毫秒", r.nrMs);
                ImGui::TableNextColumn();

                if (vanilla.valid && p != 1 && vanilla.fps > 0.0)
                    ImGui::TextColored(r.fps >= vanilla.fps ? ImVec4(0.4f, 0.9f, 0.5f, 1.0f)
                                                            : ImVec4(1.0f, 0.5f, 0.4f, 1.0f),
                                       "%+.0f%%", 100.0 * (r.fps / vanilla.fps - 1.0));
                else
                    ImGui::TextDisabled(p == 1 ? "reference" : "-");

                ImGui::TableNextColumn();

                if (r.flickerValid)
                    ImGui::Text("%.2f%%", r.flickerMean);
                else
                    ImGui::TextDisabled("-");
            }

            ImGui::EndTable();
        }

        if (!bs.report.empty() && !bs.active)
        {
            if (ImGui::Button("Open the report"))
                ShellExecuteA(nullptr, "open", bs.report.c_str(), nullptr, nullptr, SW_SHOWNORMAL);

            ImGui::SameLine();
            ImGui::TextDisabled("%s", bs.report.c_str());
        }
    }
}

// Compare and debug: the pass against itself, a held frame, the debug views.
static void GroupCompare(Config* config)
{
    bool applyModel = config->DlssNrApplyModel.value_or_default();
    if (ImGui::Checkbox("Apply the model", &applyModel))
        config->DlssNrApplyModel = applyModel;

    HelpMarker("关闭时显示未经模型修改的超分画面。");

    // Freeze the frame the model works on, so a setting change re-renders it in place -- the only
    // clean way to A/B our own settings (a moving scene confounds every other comparison). See
    // design/frame-hold.md.
    bool held = config->DlssNrHoldFrame.value_or_default();
    if (ImGui::Checkbox("Hold frame", &held))
        config->DlssNrHoldFrame = held;

    HelpMarker("冻结模型输入，便于在相同场景下比较纸白、强度、可逆模式和模型预设。测得的白点也会保持不变。\n\n不会重新执行 DLSS、FSR 或 XeSS 超分，无法比较上游设置。游戏后续的 HUD 和后处理仍会更新。隐藏菜单后仍保持定格，再次关闭此项即可恢复。");

    static const char* compareNames[] = { "Off", "Side by side", "Wipe" };
    int compare = (int) config->DlssNrCompare.value_or_default();
    if (ImGui::Combo("Compare", &compare, compareNames, IM_ARRAYSIZE(compareNames)))
        config->DlssNrCompare = (uint32_t) compare;

    HelpMarker("并排模式在左右两侧分别显示原图和处理结果，适合观察。滑动分割在同一帧上切分，不重采样，画面比例正常，可边玩边比较。\n拖动下方滑块改变分界线，位置会保存。两种模式在菜单关闭后仍有效，接缝处有细线标记。");

    if (compare != 0)
    {
        bool swap = config->DlssNrCompareSwap.value_or_default();
        if (ImGui::Checkbox("Swap sides", &swap))
            config->DlssNrCompareSwap = swap;

        bool tags = config->DlssNrCompareTags.value_or_default();
        if (ImGui::Checkbox("Label the sides", &tags))
            config->DlssNrCompareTags = tags;

        HelpMarker("直接在画面上标注两侧内容，便于截图对比。");

        if (tags)
        {
            float tagScale = config->DlssNrTagScale.value_or_default();
            if (ImGui::SliderFloat("Label size", &tagScale, 0.5f, 5.0f, "%.1fx"))
                config->DlssNrTagScale = std::clamp(tagScale, 0.5f, 5.0f);
        }

        HelpMarker("交换原图与处理结果的位置，排除观察左右两侧时的视觉偏好。");
    }

    if (compare == 1)
    {
        float zoom = config->DlssNrCompareZoom.value_or_default();
        if (ImGui::SliderFloat("Zoom", &zoom, 1.0f, 2.0f, "%.2f"))
            config->DlssNrCompareZoom = std::clamp(zoom, 1.0f, 2.0f);

        HelpMarker("控制并排模式显示范围。1 保持原比例并显示完整画面，上下留黑边。2 填满半屏并裁掉两侧，中间值可在两者之间调节。");
    }

    if (compare == 2)
    {
        float split = config->DlssNrCompareSplit.value_or_default();
        if (ImGui::SliderFloat("Split", &split, 0.0f, 1.0f, "%.2f"))
            config->DlssNrCompareSplit = std::clamp(split, 0.0f, 1.0f);

        HelpMarker("调整分界线。默认左侧为原始超分画面，右侧为处理结果。");
    }

    static const char* debugNames[] = { "Off", "Proxy (what the model sees)", "Model output (raw)",
                                        "Difference (amplified)" };
    int debugView = (int) config->DlssNrDebugView.value_or_default();
    if (ImGui::Combo("Debug view", &debugView, debugNames, IM_ARRAYSIZE(debugNames)))
        config->DlssNrDebugView = (uint32_t) debugView;

    HelpMarker("代理图显示模型输入，若画面异常请先检查白点。差异视图以灰色为中点，将模型改动放大 20 倍。纯灰表示没有变化。");
}

// Advanced cache settings: the edit cache's tolerances and gains.
static void GroupAdvancedCache(Config* config)
{
    if (CacheNeeded(config))
        return;

    const bool adaptive = config->DlssNrCacheAdaptive.value_or_default();

    if (adaptive)
    {
        float thr = config->DlssNrCacheAdaptiveThreshold.value_or_default();

        if (ImGui::SliderFloat("Fast-motion threshold", &thr, 0.01f, 0.5f, "%.2f",
                               ImGuiSliderFlags_Logarithmic))
            config->DlssNrCacheAdaptiveThreshold = std::clamp(thr, 0.001f, 1.0f);

        HelpMarker("每帧新显露的区域占比达到此值时判为快速运动。");
    }

    float depthTol = config->DlssNrCacheDepthTolerance.value_or_default();

    if (ImGui::SliderFloat("Depth tolerance", &depthTol, 0.01f, 0.5f, "%.2f", ImGuiSliderFlags_Logarithmic))
        config->DlssNrCacheDepthTolerance = std::clamp(depthTol, 0.005f, 1.0f);

    HelpMarker("允许仍被认作同一表面的帧间深度差。");

    float colourTol = config->DlssNrCacheColourTolerance.value_or_default();

    if (ImGui::SliderFloat("Colour tolerance", &colourTol, 0.1f, 4.0f, "%.2f 档",
                           ImGuiSliderFlags_Logarithmic))
        config->DlssNrCacheColourTolerance = std::clamp(colourTol, 0.05f, 8.0f);

    HelpMarker("允许复用历史效果的亮度变化范围。");

    float decay = config->DlssNrCacheHighDecay.value_or_default();

    if (ImGui::SliderFloat("Detail persistence", &decay, 0.5f, 1.0f, "%.2f"))
        config->DlssNrCacheHighDecay = std::clamp(decay, 0.0f, 1.0f);

    HelpMarker("每次复用后保留的高频细节可信度。");

    float blend = config->DlssNrCacheRefreshBlend.value_or_default();

    if (ImGui::SliderFloat("Refresh blend", &blend, 0.1f, 1.0f, "%.2f"))
        config->DlssNrCacheRefreshBlend = std::clamp(blend, 0.05f, 1.0f);

    HelpMarker("模型运行时新结果替换缓存的比例。");

    static const char* historyNames[] = { "The game's vectors", "Accumulated motion",
                                          "Reset every run" };
    int history = (int) config->DlssNrCacheModelHistory.value_or_default();

    if (history < 0 || history > 2)
        history = 1;

    if (ImGui::Combo("Model history", &history, historyNames, IM_ARRAYSIZE(historyNames)))
        config->DlssNrCacheModelHistory = (uint32_t) history;

    HelpMarker("模型依靠运动矢量移动时域历史。每 N 帧运行一次会漏掉 N-1 帧的运动。累积运动提供上次运行至今的总位移，游戏矢量仅提供一帧的位移。每次重置可避免历史错位，但噪声更多。");

    bool bilateral = config->DlssNrCacheBilateral.value_or_default();

    if (ImGui::Checkbox("Borrow from the same surface", &bilateral))
        config->DlssNrCacheBilateral = bilateral;

    HelpMarker("像素历史失效时，仅从属于同一表面的邻近像素借用效果。");

    float lowGain = config->DlssNrCacheLowGain.value_or_default();

    if (ImGui::SliderFloat("Lighting gain", &lowGain, 0.0f, 3.0f, "%.2f"))
        config->DlssNrCacheLowGain = std::clamp(lowGain, 0.0f, 4.0f);

    float highGain = config->DlssNrCacheHighGain.value_or_default();

    if (ImGui::SliderFloat("Detail gain", &highGain, 0.0f, 3.0f, "%.2f"))
        config->DlssNrCacheHighGain = std::clamp(highGain, 0.0f, 4.0f);

    if (ImGui::SmallButton("Reset##cachegains"))
    {
        config->DlssNrCacheLowGain = 1.0f;
        config->DlssNrCacheHighGain = 1.0f;
    }

    HelpMarker("分别放大单遍光照和细节效果，近似多遍处理，无需再运行模型。增益作用于对数空间，2 代表变化档数加倍。两项都为 1 时等同单遍。可用 tools/dlssnr_cache/calibrate_multipass.py 根据单遍和双遍采集结果拟合。");
}

// Developer tools: model creation, the cache's debug views and the measurement dump.
static void GroupDeveloper(Config* config)
{
    bool privateCreate = config->DlssNrPrivateCreate.value_or_default();

    if (ImGui::Checkbox("Create the model on our own queue", &privateCreate))
        config->DlssNrPrivateCreate = privateCreate;

    HelpMarker("在 OptiScaler 独立命令列表和队列中构建模型，并在游戏帧使用前完成。在游戏帧内构建可能导致 GPU 无响应，尤其是开启帧生成时。关闭后沿用原方式。");

    static const char* cacheDebugNames[] = { "Off",           "Confidence",   "Lighting band", "Detail band",
                                             "Rejection mask", "Age of the edit", "Staleness" };
    int cacheDebug = (int) config->DlssNrCacheDebugView.value_or_default();

    if (cacheDebug < 0 || cacheDebug > 6)
        cacheDebug = 0;

    if (ImGui::Combo("Cache debug view", &cacheDebug, cacheDebugNames, IM_ARRAYSIZE(cacheDebugNames)))
        config->DlssNrCacheDebugView = (uint32_t) cacheDebug;

    HelpMarker("可信度中绿色表示保留自身细节，红色表示历史失效，借用同表面低频效果。光照和细节以灰色为中点。\n拒绝遮罩需启用指纹检查。绿色为通过，红色为指纹不符，橙色为深度不符。帧龄表示上次运行后的帧数，陈旧度表示累计运动量。两者从黑、蓝、绿、黄过渡到红色（8）。");

    int dumpFrames = (int) config->DlssNrCacheDumpFrames.value_or_default();

    if (ImGui::SliderInt("Dump length", &dumpFrames, 2, 32))
        config->DlssNrCacheDumpFrames = (uint32_t) std::clamp(dumpFrames, 2, 32);

    const auto st = DlssNr::GetCacheStatus();

    if (st.dumpActive)
        ImGui::BeginDisabled();

    if (ImGui::Button("Dump frames for measurement"))
        DlssNr::RequestCacheDump();

    if (st.dumpActive)
        ImGui::EndDisabled();

    HelpMarker("将连续帧导出到 OptiScaler 旁的 dlssnr-cachedump，包含原图、模型结果、运动和深度。导出期间逐帧运行模型，供 tools/dlssnr_cache/measure_reprojection.py 对比间隔 1、2、4、8 帧的复用效果。\n内存开销很高（1440p 每帧约 120 MB），写入时会卡顿。请在录制时移动视角，静止画面无法测量。");

    if (st.dumpActive)
        ImGui::TextDisabled("Recording...");
    else if (st.dumpWritten > 0)
        ImGui::TextDisabled("上次已导出 %u 帧。", st.dumpWritten);
}

void RenderMenu(Config* config, float menuResScale)
{
    // DLSS Neural Rendering -----------------------------
    // The essentials first -- on or off, a preset, the look -- then everything else folded away.
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader("DLSS Neural Rendering"); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        SectionStatus(config);

        ImGui::Spacing();
        ImGui::PushItemWidth(220.0f * menuResScale);

        ImGui::SeparatorText("Quick setup");
        SectionQuickSetup(config);

        ImGui::SeparatorText("Look");
        SectionLook(config);

        ImGui::SeparatorText("Frame generation");
        SectionFrameGen(config);

        ImGui::SeparatorText("Frame rate check");
        SectionLive(config);

        ImGui::SeparatorText("More settings");
        ImGui::TextDisabled("Optional: a preset already sets all of these.");

        if (BeginGroup("Performance (model resolution, passes, background model)"))
        {
            GroupPerformance(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Image stability (flicker, pulsing, light pop-in)"))
        {
            GroupStability(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Anti-ghosting"))
        {
            GroupAntiGhost(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Model cadence (how often it runs)"))
        {
            GroupCadence(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Model tuning (intensity, structure, skin)"))
        {
            GroupModel(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Colour and white point"))
        {
            GroupColour(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Benchmark"))
        {
            GroupBenchmark(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Compare and debug"))
        {
            GroupCompare(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Advanced cache settings"))
        {
            GroupAdvancedCache(config);
            ImGui::TreePop();
        }

        if (BeginGroup("Developer tools"))
        {
            GroupDeveloper(config);
            ImGui::TreePop();
        }

        ImGui::PopItemWidth();
    }
}


// The line on screen: what Neural Rendering runs as and the frames the game renders per second. Shown
// for a few seconds after every switch of the comparison key, during a benchmark, and all the time when
// asked for -- never otherwise.
bool OverlayWanted()
{
    if (Config::Instance()->DlssNrShowStats.value_or_default())
        return true;

    if (DlssNr::SecondsSinceCompareSwitch() < 4.0)
        return true;

    return DlssNr::GetLiveStats().benchmark;
}

void RenderOverlay(float alpha)
{
    if (!OverlayWanted())
        return;

    const auto live = DlssNr::GetLiveStats();
    const int key = Config::Instance()->DlssNrCompareKey.value_or_default();

    char keyName[16] = "";

    if (key >= VK_F1 && key <= VK_F24)
        snprintf(keyName, sizeof(keyName), "F%d", key - VK_F1 + 1);
    else if (key > 0)
        snprintf(keyName, sizeof(keyName), "按键 %d", key);

    const ImVec4 tint = live.benchmark                                        ? ImVec4(0.45f, 0.7f, 1.0f, 1.0f)
                        : !live.enabled                                       ? ImVec4(0.7f, 0.7f, 0.7f, 1.0f)
                        : live.compare == DlssNr::CompareMode::Vanilla       ? ImVec4(0.95f, 0.6f, 0.3f, 1.0f)
                                                                              : ImVec4(0.4f, 0.9f, 0.5f, 1.0f);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 14.0f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(std::max(alpha, 0.6f));

    if (ImGui::Begin("DlssNrLive", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove))
    {
        if (live.benchmark)
            ImGui::TextColored(tint, "DLSS 5 基准测试 - %s - 请保持静止", ChineseText(live.mode));
        else
            ImGui::TextColored(tint, "DLSS 5: %s", ChineseText(live.enabled ? live.mode : "Off"));

        ImGui::SameLine();
        ImGui::Text(" 丨 渲染 %.1f FPS", live.renderedFps);

        if (live.enabled)
        {
            ImGui::SameLine();
            ImGui::Text(" 丨 耗时 %.2f 毫秒", live.nrMs);
        }

        if (!live.benchmark && keyName[0] != 0)
        {
            ImGui::SameLine();
            ImGui::TextDisabled(" 丨 按 %s 切换", keyName);
        }

        // The edit cache, with ShowStats: its cadence, what it rejects, and the GPU time of each of its
        // own passes (measured only while this line is shown).
        if (live.enabled && live.cache && Config::Instance()->DlssNrShowStats.value_or_default())
        {
            const auto cs = DlssNr::GetCacheStatus();

            if (cs.historyValid)
            {
                ImGui::TextDisabled("缓存：每 %u 帧运行一次，视角 %.1f 像素/帧，深度拒绝 %.1f%%，指纹拒绝 %.1f%%",
                                    cs.intervalNow, cs.speed, 100.0f * cs.lastRejected, 100.0f * cs.printRejected);

                if (cs.costRefresh > 0.0 && cs.costCached > 0.0)
                    ImGui::TextDisabled("耗时：运行模型 %.2f 毫秒，跳过模型 %.2f 毫秒%s", cs.costRefresh, cs.costCached,
                                        cs.budgetFloor > 0
                                            ? std::format(" 丨 预算允许的最短间隔为 {} 帧", cs.budgetFloor).c_str()
                                            : "");

                char line[256] = "";
                int used = 0;
                double total = 0.0;

                for (int i = 0; i < DlssNr::CacheStatus::kStages && used < (int) sizeof(line) - 32; ++i)
                {
                    if (cs.stageMs[i] < 0.0)
                        continue;

                    used += snprintf(line + used, sizeof(line) - used, "%s%s %.3f", used > 0 ? "  " : "",
                                     cs.stageName[i], cs.stageMs[i]);

                    // The capture runs only on the frames the model runs; the rest make a frame without it.
                    if (i != DlssNr::CacheStatus::kStages - 1)
                        total += cs.stageMs[i];
                }

                if (used > 0)
                    ImGui::TextDisabled("GPU 毫秒：%s 丨 不运行模型的帧 %.3f", line, total);

                if (cs.asyncOn)
                    ImGui::TextDisabled("后台模型独立队列耗时 %.2f 毫秒，延后 2 帧应用（累计 %llu 次）",
                                        cs.asyncModelMs, cs.asyncLanded);

                // The pulse probe: how much the edit's regional light moves on the frame the model runs against the
                // others (the light pulsing at long intervals is the first above the rest).
                if (cs.pulsePhases > 1)
                {
                    float others = 0.0f;
                    int n = 0;

                    for (unsigned int i = 1; i < cs.pulsePhases; ++i)
                    {
                        if (cs.pulseStep[i] >= 0.0f)
                        {
                            others += cs.pulseStep[i];
                            ++n;
                        }
                    }

                    if (n > 0 && cs.pulseStep[0] >= 0.0f)
                        ImGui::TextDisabled("光照稳定性：模型帧 %.4f 档，其他帧 %.4f 档（%.2f 倍）",
                                            cs.pulseStep[0], others / n, cs.pulseStep[0] / std::max(others / n, 1e-6f));
                }
            }
        }
    }

    ImGui::End();
}

} // namespace DlssNr

