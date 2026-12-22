#pragma once
#include "SysUtils.h"
#include "State.h"

#include <optional>
#include <filesystem>

enum HasDefaultValue
{
    WithDefault,
    NoDefault,
    SoftDefault // Change always gets saved to the config
};

template <class T, HasDefaultValue defaultState = WithDefault> class CustomOptional : public std::optional<T>
{
  private:
    T _defaultValue;
    std::optional<T> _configIni;
    bool _volatile;

  public:
    CustomOptional(T defaultValue)
        requires(defaultState != NoDefault)
        : std::optional<T>(), _defaultValue(std::move(defaultValue)), _configIni(std::nullopt), _volatile(false)
    {
    }

    CustomOptional()
        requires(defaultState == NoDefault)
        : std::optional<T>(), _defaultValue(T {}), _configIni(std::nullopt), _volatile(false)
    {
    }

    // Prevents a change from being saved to ini
    constexpr void set_volatile_value(const T& value)
    {
        if (!_volatile)
        { // make sure the previously set value is saved
            if (this->has_value())
                _configIni = this->value();
            else
                _configIni = std::nullopt;
        }
        _volatile = true;
        std::optional<T>::operator=(value);
    }

    // Prevents the reset from being saved to ini
    constexpr void reset_volatile()
    {
        if (!_volatile)
        {
            if (this->has_value())
                _configIni = this->value();
            else
                _configIni = std::nullopt;
        }
        _volatile = true;
        std::optional<T>::reset();
    }

    // Use this when first setting a CustomOptional
    constexpr void set_from_config(const std::optional<T>& opt)
    {
        if (!this->has_value())
        {
            _configIni = opt;
            std::optional<T>::operator=(opt);
        }
    }

    constexpr CustomOptional& operator=(const T& value)
    {
        _volatile = false;
        std::optional<T>::operator=(value);
        return *this;
    }

    constexpr CustomOptional& operator=(T&& value)
    {
        _volatile = false;
        std::optional<T>::operator=(std::move(value));
        return *this;
    }

    constexpr CustomOptional& operator=(const std::optional<T>& opt)
    {
        _volatile = false;
        std::optional<T>::operator=(opt);
        return *this;
    }

    constexpr CustomOptional& operator=(std::optional<T>&& opt)
    {
        _volatile = false;
        std::optional<T>::operator=(std::move(opt));
        return *this;
    }

    // Needed for string literals for some reason
    constexpr CustomOptional& operator=(const char* value)
        requires std::same_as<T, std::string>
    {
        _volatile = false;
        std::optional<T>::operator=(T(value));
        return *this;
    }

    constexpr T value_or_default() const&
        requires(defaultState != NoDefault)
    {
        return this->has_value() ? this->value() : _defaultValue;
    }

    constexpr T value_or_default() &&
        requires(defaultState != NoDefault)
    {
        return this->has_value() ? std::move(this->value()) : std::move(_defaultValue);
    }

    constexpr std::optional<T> value_for_config()
        requires(defaultState == WithDefault)
    {
        if (_volatile)
        {
            if (_configIni != _defaultValue)
                return _configIni;

            return std::nullopt;
        }

        if (!this->has_value() || *this == _defaultValue)
            return std::nullopt;

        return this->value();
    }

    constexpr std::optional<T> value_for_config()
        requires(defaultState != WithDefault)
    {
        if (_volatile)
            return _configIni;

        if (this->has_value())
            return this->value();

        return std::nullopt;
    }

    constexpr T value_for_config_or(T other)
    {
        auto option = value_for_config();

        if (option.has_value())
            return option.value();
        else
            return other;
    }
};

constexpr inline int UnboundKey = -1;
constexpr uint32_t NV_PRESET_LATEST = 0x00FFFFFF;

enum FpsOverlayPos : uint32_t
{
    FpsOverlayPos_TopLeft,
    FpsOverlayPos_TopRight,
    FpsOverlayPos_BottomLeft,
    FpsOverlayPos_BottomRight,
    FpsOverlayPos_TopCenter,
    FpsOverlayPos_BottomCenter,
    FpsOverlayPos_Custom, // FpsOverlayPosX/Y
    FpsOverlayPos_COUNT,
};

enum FpsOverlayShadow : uint32_t
{
    FpsOverlayShadow_Off,
    FpsOverlayShadow_Shadow,
    FpsOverlayShadow_Outline,
    FpsOverlayShadow_COUNT,
};

enum FpsOverlay : uint32_t
{
    FpsOverlay_JustFPS,
    FpsOverlay_Simple,
    FpsOverlay_Detailed,
    FpsOverlay_DetailedGraph,
    FpsOverlay_Full,
    FpsOverlay_FullGraph,
    FpsOverlay_LowLatencyTimings,
    FpsOverlay_Custom, // FpsOverlayRows and FpsOverlayFpsRow
    FpsOverlay_COUNT,
};

// What the FPS row shows with the FPS
enum FpsOverlayFpsRow : uint32_t
{
    FpsOverlayFpsRow_JustFps,   // Only the number
    FpsOverlayFpsRow_FrameTime, // The API, frame time, frame generation and upscaler
    FpsOverlayFpsRow_Average,   // The API, average FPS, frame generation and upscaler
    FpsOverlayFpsRow_COUNT,
};

// Output scaling downscaler
enum class Scaler : uint32_t
{
    FSR1 = 0,
    Bicubic = 1,
    CatmullRom = 2,
    Lanczos2 = 3,
    Lanczos3 = 4,
    Kaiser2 = 5,
    Kaiser3 = 6,
    Magic = 7,
    Count
};

enum class ForceReflex : uint32_t
{
    InGame,
    ForceDisable,
    ForceEnable,
    Count
};

enum class LFX1Mode : uint32_t
{
    Conservative,
    Aggressive,
    ReflexIDs,
    Count
};

enum class LowLatencyInput : uint32_t
{
    None,
    Auto,
    AntiLag2,
    Reflex,
    XeLL,
    UeLowLatency,
    OptiScaler, // OptiScaler's own Streamline (DLSSG output) when the game has no low latency of its own
    _
};

enum class LowLatencyMode : uint32_t
{
    None,
    Auto,
    LatencyFlex1, // The original LatencyFleX
    AntiLag2,
    XeLL,
    AntiLagVk,
    Reflex,
    FpsLimiter,
    LatencyFlex2, // OptiScaler's LatencyFleX 2, D3D12, D3D11 on DXVK and Vulkan
    _
};

// Overlap of the frame generation with the game's next frame (framegen/overlap/), where the game's next frame may start
enum class FGOverlapMode : uint32_t
{
    Off,
    AfterFirstFrame, // after the first generated frame of the set
    AfterCapture,    // after the capture of the set's inputs
};

template <> struct EnumConfig<FGOverlapMode>
{
    static constexpr auto default_value = FGOverlapMode::Off;

    static constexpr std::pair<FGOverlapMode, std::string_view> mapping[] = {
        { FGOverlapMode::Off, "off" },
        { FGOverlapMode::AfterFirstFrame, "afterfirstframe" },
        { FGOverlapMode::AfterCapture, "aftercapture" },
    };
};

// What fills the parts of the screen that nothing else covers, the values are the shaders' EdgeMode
enum class ReprojectionFill : uint32_t
{
    Debug = 0,
    StrechEdge = 1,
    Image = 2, // the image as it was rendered, not moved
    SoftEdge = 4,
};

template <> struct EnumConfig<ReprojectionFill>
{
    static constexpr auto default_value = ReprojectionFill::Image;

    static constexpr std::pair<ReprojectionFill, std::string_view> mapping[] = {
        { ReprojectionFill::StrechEdge, "strech" },
        { ReprojectionFill::Image, "image" },
        { ReprojectionFill::Debug, "debug" },
        { ReprojectionFill::SoftEdge, "soft" }
    };
};

// How the moved image, the frame generation and cache fills and the edge fill meet, the values are the shaders'
// EdgeBlend
enum class ReprojectionBlend : uint32_t
{
    None,
    Dithering,
    Noise,
    Crossfade,
};

template <> struct EnumConfig<ReprojectionBlend>
{
    static constexpr auto default_value = ReprojectionBlend::Dithering;

    static constexpr std::pair<ReprojectionBlend, std::string_view> mapping[] = {
        { ReprojectionBlend::None, "none" },
        { ReprojectionBlend::Dithering, "dithering" },
        { ReprojectionBlend::Noise, "noise" },
        { ReprojectionBlend::Crossfade, "crossfade" }
    };
};

// What the presented frame gets warped to
enum class ReprojectionSource : uint32_t
{
    Auto,   // Mouse, Camera while 3rd person is detected
    Mouse,  // rotation from the mouse movement
    Camera, // the newest camera the game has given
};

template <> struct EnumConfig<ReprojectionSource>
{
    static constexpr auto default_value = ReprojectionSource::Auto;

    static constexpr std::pair<ReprojectionSource, std::string_view> mapping[] = {
        { ReprojectionSource::Auto, "auto" },
        { ReprojectionSource::Mouse, "mouse" },
        { ReprojectionSource::Camera, "camera" }
    };
};

// How much of the camera movement the warp to a newer game camera follows
enum class ReprojectionCameraTranslation : uint32_t
{
    Full,
    OrbitOnly, // only the movement that comes from the rotation around the orbit pivot
    None,
};

template <> struct EnumConfig<ReprojectionCameraTranslation>
{
    static constexpr auto default_value = ReprojectionCameraTranslation::Full;

    static constexpr std::pair<ReprojectionCameraTranslation, std::string_view> mapping[] = {
        { ReprojectionCameraTranslation::Full, "full" },
        { ReprojectionCameraTranslation::OrbitOnly, "orbit" },
        { ReprojectionCameraTranslation::None, "none" }
    };
};

enum class MenuTheme : uint32_t
{
    Dark,
    Light,
    Modern, // Comes with its own colors, font and sizes
};

template <> struct EnumConfig<MenuTheme>
{
    static constexpr auto default_value = MenuTheme::Dark;

    static constexpr std::pair<MenuTheme, std::string_view> mapping[] = { { MenuTheme::Dark, "dark" },
                                                                          { MenuTheme::Light, "light" },
                                                                          { MenuTheme::Modern, "modern" } };
};

class Config
{
  public:
    Config();

    // Init flags
    CustomOptional<bool, NoDefault> DepthInverted;
    CustomOptional<bool, NoDefault> AutoExposure;
    CustomOptional<bool, NoDefault> HDR;
    CustomOptional<bool, NoDefault> JitterCancellation;
    CustomOptional<bool, NoDefault> DisplayResolution;
    CustomOptional<bool, NoDefault> DynamicResolution;
    CustomOptional<bool, NoDefault> DisableReactiveMask;
    CustomOptional<float> DlssReactiveMaskBias { 0.45f };

    // Logging
    CustomOptional<bool> LogToFile { false };
    CustomOptional<bool> LogD3D12Dred { false };
    CustomOptional<bool> LogToConsole { false };
    CustomOptional<bool> LogToDebug { false };
    CustomOptional<bool> LogToNGX { false };
    CustomOptional<bool> OpenConsole { false };
    CustomOptional<bool> DebugWait { false }; // not in ini
    CustomOptional<int> LogLevel { 0 };
    CustomOptional<std::wstring> LogFileName { L"OptiScaler.log" };
    CustomOptional<bool> LogSingleFile { true };
    CustomOptional<bool> LogAsync { false };
    CustomOptional<int> LogAsyncThreads { 4 };
    CustomOptional<bool> CreateDumps { false };

    // XeSS
    CustomOptional<bool> BuildPipelines { true };
    CustomOptional<int32_t> NetworkModel { 0 };
    CustomOptional<bool> CreateHeaps { true };

    // DLSS
    CustomOptional<bool> DLSSEnabled { true };
    CustomOptional<bool> RenderPresetOverride { false };
    CustomOptional<uint32_t> RenderPresetForAll { 0 };
    CustomOptional<uint32_t> RenderPresetDLAA { 0 };
    CustomOptional<uint32_t> RenderPresetUltraQuality { 0 };
    CustomOptional<uint32_t> RenderPresetQuality { 0 };
    CustomOptional<uint32_t> RenderPresetBalanced { 0 };
    CustomOptional<uint32_t> RenderPresetPerformance { 0 };
    CustomOptional<uint32_t> RenderPresetUltraPerformance { 0 };

    // DLSSD
    CustomOptional<bool> DLSSDRenderPresetOverride { false };
    CustomOptional<uint32_t> DLSSDRenderPresetForAll { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetDLAA { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetUltraQuality { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetQuality { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetBalanced { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetPerformance { 0 };
    CustomOptional<uint32_t> DLSSDRenderPresetUltraPerformance { 0 };

    // Nukems
    CustomOptional<bool> NvngxFGMakeDepthCopy { false };

    // Libraries
    CustomOptional<std::wstring, NoDefault> MainDllPath;
    CustomOptional<std::wstring, NoDefault> FfxDx12Path;
    CustomOptional<std::wstring, NoDefault> FfxDx12SRPath;
    CustomOptional<std::wstring, NoDefault> FfxDx12FGPath;
    CustomOptional<std::wstring, NoDefault> FfxDx12RRPath;
    CustomOptional<std::wstring, NoDefault> FfxDx12RCPath;
    CustomOptional<std::wstring, NoDefault> FfxVkPath;
    CustomOptional<std::wstring, NoDefault> FfxVkSRPath;
    CustomOptional<std::wstring, NoDefault> FfxVkFGPath;
    CustomOptional<std::wstring, NoDefault> XeSSLibrary;
    CustomOptional<std::wstring, NoDefault> XeFGLibrary;
    CustomOptional<std::wstring, NoDefault> XeLLLibrary;
    CustomOptional<std::wstring, NoDefault> XeSSDx11Library;
    CustomOptional<std::wstring, NoDefault> NvngxPath;
    CustomOptional<std::wstring, NoDefault> NVNGX_DLSS_Library;
    CustomOptional<std::wstring, NoDefault> DLSSFeaturePath;

    // Sharpness
    CustomOptional<SharpenShader> SharpnessShader { SharpenShader::RCAS };
    CustomOptional<bool> OverrideSharpness { false };
    CustomOptional<float> Sharpness { 0.4f };

    // RCAS
    CustomOptional<bool> RcasEnabled { false };
    CustomOptional<bool> ContrastEnabled { false };
    CustomOptional<float> Contrast { 0.0f };

    // DA Sharpening
    CustomOptional<float, NoDefault> DADepthScale;
    CustomOptional<float, NoDefault> DADepthBias;
    CustomOptional<bool, NoDefault> DAClampOutput;

    // BaBa Neural Sharpening
    CustomOptional<int> BabaNeuralModel { 0 };             // 0 = Model A (standard), 1 = Model B (edge-enhanced)
    CustomOptional<float> BabaNeuralEdgeResponse { 0.0f }; // -1 smooth edges, +1 enhance edges
    CustomOptional<int> BabaNeuralDebugView { 0 };         // 0 = normal, 1 = sharpening map, 2 = residual map

    // OptiSharpen
    // 0 = Natural D10, 1 = B50-E1, 2 = Crisp D10 p50, 3 = GT-16-Rich (fp32 on Dx11, fp16 packed on Dx12 / Vulkan)
    CustomOptional<int> OptiSharpenModel { 0 };
    CustomOptional<int> OptiSharpenDebugView { 0 }; // 0 = normal, 1 = sharpening map, 2 = change magnitude

    // MAS
    CustomOptional<bool> MotionSharpnessEnabled { false };
    CustomOptional<bool> MotionSharpnessDebug { false };
    CustomOptional<float> MotionSharpness { 0.2f };
    CustomOptional<float> MotionThreshold { 0.0f };
    CustomOptional<float> MotionScaleLimit { 10.0f };

    // Magnifier
    CustomOptional<bool> MagnifierEnabled { false };
    CustomOptional<float> MagnifierSize { 15.f }; // % of screen Height
    CustomOptional<int> MagnifierZoomFactor { 4 };
    CustomOptional<float> MagnifierBorderSize { 0.3f };   // % of screen Height
    CustomOptional<float> MagnifierCursorOffsetX { 0.f }; // Pixels
    CustomOptional<float> MagnifierCursorOffsetY { 0.f }; // Pixels
    CustomOptional<float, NoDefault> MagnifierStaticPosX; // % of screen Width, static pos enabled if both are defined
    CustomOptional<float, NoDefault> MagnifierStaticPosY; // % of screen Height

    // Menu
    CustomOptional<float, NoDefault> MenuScale;
    CustomOptional<float, NoDefault> MenuHeight; // Unscaled, no value means default height
    CustomOptional<bool, SoftDefault> OverlayMenu { true };
    CustomOptional<int> ShortcutKey { VK_INSERT };
    CustomOptional<bool> ExtendedLimits { false };
    CustomOptional<bool> ShowFps { false };
    /// 0 Top Left, 1 Top Right, 2 Bottom Left, 3 Bottom Right
    CustomOptional<FpsOverlayPos> FpsOverlayPosition { FpsOverlayPos_TopLeft };
    /// 0 Only FPS, 1 +Avg FPS & Upscaler info 2 +Frame Time,
    /// 3 +Upscaler Time, 4 +Frame Time Graph, 5 +Upscaler Time Graph
    /// 6 +Low latency timings, 7 Custom rows
    CustomOptional<FpsOverlay> FpsOverlayType { FpsOverlay_FullGraph };
    CustomOptional<int> FpsShortcutKey { VK_PRIOR };
    CustomOptional<int> FpsCycleShortcutKey { VK_NEXT };
    CustomOptional<bool> FpsOverlayHorizontal { false };
    CustomOptional<bool> FpsOverlayShowRatio { false };
    CustomOptional<bool> FpsOverlayCompactLabels { false };
    CustomOptional<bool> FpsOverlayHideAverages { false };
    CustomOptional<bool> FpsOverlayHideApi { false };
    CustomOptional<bool> FpsOverlayHideUpscaler { false };
    // Rows of the Custom overlay type in their order, comma separated keys, hidden ones start with -.
    // No value means the default overlay type's rows
    CustomOptional<std::string, NoDefault> FpsOverlayRows;
    CustomOptional<FpsOverlayFpsRow> FpsOverlayFpsRowType { FpsOverlayFpsRow_Average }; // Of the Custom type
    CustomOptional<float, NoDefault> FpsOverlayRowSpacing; // No value means the default spacing
    // Milliseconds the values that change every frame are kept, 0 updates them every frame
    CustomOptional<float> FpsOverlayUpdateInterval { 0.0f };
    CustomOptional<float> FpsOverlayAlpha { 0.45f };
    CustomOptional<float, NoDefault> FpsScale; // No value means same as MenuScale
    CustomOptional<float> FpsOverlayGraphHeight { 1.0f };
    // Position for FpsOverlayPos_Custom, 0.0 left/top to 1.0 right/bottom
    CustomOptional<float> FpsOverlayPosX { 0.0f };
    CustomOptional<float> FpsOverlayPosY { 0.0f };
    // Font file in the Windows fonts folder or a full path, no value means the menu font
    CustomOptional<std::string, NoDefault> FpsOverlayFont;
    CustomOptional<float, NoDefault> FpsOverlayFontSize; // No value means the menu font size
    CustomOptional<float> FpsOverlayLetterSpacing { 0.0f };
    // Labels are the names like FPS:, values their numbers
    CustomOptional<float> FpsOverlayLabelScale { 1.0f };
    CustomOptional<float> FpsOverlayValueScale { 1.0f };
    // 0xRRGGBB, used when the overlays don't use the theme colors
    CustomOptional<uint32_t> FpsOverlayLabelColor { 0xEAEAEA };
    CustomOptional<uint32_t> FpsOverlayValueColor { 0xFFFFFF };
    CustomOptional<uint32_t> FpsOverlayGraphColor { 0x00FF00 };
    CustomOptional<uint32_t> FpsOverlayBGColor { 0x000000 };
    CustomOptional<FpsOverlayShadow> FpsOverlayShadowType { FpsOverlayShadow_Shadow };
    CustomOptional<float> FpsOverlayShadowStrength { 0.4f };
    CustomOptional<uint32_t> FpsOverlayShadowColor { 0x000000 };
    CustomOptional<float> FpsOverlayRounding { 2.0f };
    CustomOptional<float> MenuRounding { 2.0f };
    CustomOptional<bool> UseHQFont { true };
    CustomOptional<bool> DisableSplash { false };
    CustomOptional<float> FontSize { 14.0f };
    CustomOptional<std::wstring, NoDefault> TTFFontPath;
    CustomOptional<int> FGShortcutKey { VK_END };
    CustomOptional<MenuTheme> Theme { MenuTheme::Dark };
    CustomOptional<bool> OverlaysUseTheme { false };
    CustomOptional<float> MenuAccentColorR { 0.00f };
    CustomOptional<float> MenuAccentColorG { 0.40f };
    CustomOptional<float> MenuAccentColorB { 0.77f };
    CustomOptional<float> MenuBGColorR { 0.0f };
    CustomOptional<float> MenuBGColorG { 0.0f };
    CustomOptional<float> MenuBGColorB { 0.0f };
    CustomOptional<float> MenuBGColorA { 0.93f };
    CustomOptional<bool> MenuBlur { true };
    CustomOptional<float> MenuBlurStrength { 1.0f };
    CustomOptional<bool> CustomTabEnabled { true };
    CustomOptional<std::string> CustomTabCards {
        "upscaler,sharpness,fg_selection,fg_fsrfg,fg_xefg,fg_dlssg,fg_flipmeter,"
        "fg_reprojection,fg_optifg,fg_nvngx,fg_fsrfg_inputs,fg_sl_inputs,framerate"
    }; // Comma separated ids of the boxes

    // Hooks
    CustomOptional<bool> HookOriginalNvngxOnly { false };
    CustomOptional<bool> EarlyHooking { false };
    CustomOptional<bool, SoftDefault> UseNtdllHooks { true };

    // Upscale Ratio Override
    CustomOptional<bool> UpscaleRatioOverrideEnabled { false };
    CustomOptional<float> UpscaleRatioOverrideValue { 1.3f };

    // DRS
    CustomOptional<bool> DrsMinOverrideEnabled { false };
    CustomOptional<bool> DrsMaxOverrideEnabled { false };

    // Quality Overrides
    CustomOptional<bool> QualityRatioOverrideEnabled { false };
    CustomOptional<float> QualityRatio_DLAA { 1.0f };
    CustomOptional<float> QualityRatio_UltraQuality { 1.3f };
    CustomOptional<float> QualityRatio_Quality { 1.5f };
    CustomOptional<float> QualityRatio_Balanced { 1.7f };
    CustomOptional<float> QualityRatio_Performance { 2.0f };
    CustomOptional<float> QualityRatio_UltraPerformance { 3.0f };

    // ProcessFilter
    CustomOptional<std::wstring, NoDefault> TargetProcess;
    CustomOptional<std::wstring> ProcessExclusionList = {
        L"crashpad_handler.exe|crashreport.exe|crashreporter.exe|crs-handler.exe|crs-uploader.exe|crs-video.exe|"
        L"unitycrashhandler64.exe|idtechlauncher.exe|cefviewwing.exe|ace-setup64.exe|ace-service64.exe|"
        L"qtwebengineprocess.exe|platformprocess.exe|bugsplathd64.exe|bssndrpt64.exe|pspcsdkappmgr.exe|pspcsdkcore.exe|"
        L"pspcsdkstttts.exe|pspcsdktelemetry.exe|pspcsdkui.exe|pspcsdkupdatechecker.exe|pspcsdkvoicechat.exe|"
        L"pspcsdkwebview.exe|windhawk.exe|vscodium.exe|crash_reporter.exe|steamerrorreporter64.exe|crashreportclient."
        L"exe|edcefcrashpadprocess.exe|edcefrenderprocess.exe|unicrashreporter.exe"
    };

    // Hotfixes
    CustomOptional<bool> CheckForUpdate { true };
    CustomOptional<bool, SoftDefault> DisableOverlays { false };

    CustomOptional<bool> SimulateWaitableObject { false };

    CustomOptional<float, NoDefault> MipmapBiasOverride; // disabled by default
    CustomOptional<bool> MipmapBiasFixedOverride { false };
    CustomOptional<bool> MipmapBiasScaleOverride { false };
    CustomOptional<bool> MipmapBiasOverrideAll { false };

    CustomOptional<int, NoDefault> AnisotropyOverride; // disabled by default
    CustomOptional<bool> AnisotropyModifyComp { true };
    CustomOptional<bool> AnisotropyModifyMinMax { true };
    CustomOptional<bool> AnisotropySkipPointFilter { true };

    CustomOptional<int, NoDefault> RoundInternalResolution; // disabled by default

    CustomOptional<int, NoDefault> SkipFirstFrames; // disabled by default
    CustomOptional<bool, SoftDefault> RestoreComputeSignature { false };
    CustomOptional<bool, SoftDefault> RestoreGraphicSignature { false };
    CustomOptional<bool, SoftDefault> ExtendedStateRestore { false };

    CustomOptional<bool> UsePrecompiledShaders { true };

    CustomOptional<bool> UseGenericAppIdWithDlss { false };
    CustomOptional<bool> PreferDedicatedGpu { true };
    CustomOptional<bool> PreferFirstDedicatedGpu { false };

    CustomOptional<int32_t, NoDefault> ColorResourceBarrier;    // disabled by default
    CustomOptional<int32_t, NoDefault> MVResourceBarrier;       // disabled by default
    CustomOptional<int32_t, NoDefault> DepthResourceBarrier;    // disabled by default
    CustomOptional<int32_t, NoDefault> ExposureResourceBarrier; // disabled by default
    CustomOptional<int32_t, NoDefault> MaskResourceBarrier;     // disabled by default
    CustomOptional<int32_t, NoDefault> OutputResourceBarrier;   // disabled by default

    CustomOptional<bool, SoftDefault> CreateD3D12DeviceForLuma { false };

    // Upscalers
    CustomOptional<Upscaler, SoftDefault> Dx11Upscaler { Upscaler::FSR22 };
    CustomOptional<Upscaler, SoftDefault> Dx12Upscaler { Upscaler::XeSS };
    CustomOptional<Upscaler, SoftDefault> VulkanUpscaler { Upscaler::FSR22 };

    // Output Scaling
    CustomOptional<bool> OutputScalingEnabled { false };
    CustomOptional<float> OutputScalingMultiplier { 1.5f };
    CustomOptional<Scaler> OutputScalingDownscaler { Scaler::FSR1 };

    // FSR
    CustomOptional<bool> FsrDebugView { false };
    CustomOptional<int> FfxUpscalerIndex { 0 };
    // Custom upscaler name (misc/CustomProviders.h) of each API, stored in the API's upscaler setting in place of
    // the upscaler it runs as, empty for the regular upscalers
    CustomOptional<std::string, NoDefault> CustomUpscalerDx11;
    CustomOptional<std::string, NoDefault> CustomUpscaler;
    CustomOptional<std::string, NoDefault> CustomUpscalerVk;
    // Folder in custom with a dlssd for the game's ray reconstruction, RRUpscaler in the ini, empty for auto
    CustomOptional<std::string, NoDefault> CustomRRUpscaler;
    // Regular upscaler running the game's ray reconstruction without denoising, RRUpscaler in the ini, empty for DLSSD
    CustomOptional<Upscaler, NoDefault> RRRegularUpscaler;
    // Regular upscalers can be picked for ray reconstruction, which is then offered to the game without a DLSSD
    CustomOptional<bool> RRAllowRegularUpscalers { false };

    // UpscalerIndex of [FSR] for the regular FFX upscaler, of [<name>] for a custom one
    CustomOptional<int>& FfxUpscalerIndexFor(const std::string& custom)
    {
        if (custom.empty())
            return FfxUpscalerIndex;

        // Entries never move, the reference stays valid outside the lock
        std::scoped_lock lock(_customIndexMutex);
        return _ffxCustomUpscalerIndex.try_emplace(custom, 0).first->second;
    }
    CustomOptional<int> FfxFGIndex { 0 };
    CustomOptional<bool> FsrUseMaskForTransparency { true };
    CustomOptional<bool> FsrNonLinearColorSpace { false };
    CustomOptional<bool> FsrNonLinearSRGB { false };
    CustomOptional<bool> FsrNonLinearPQ { false };
    CustomOptional<bool> FsrAgilitySDKUpgrade { false };

    // Stability preset values
    CustomOptional<float> FsrVelocity { 0.5f };
    CustomOptional<float> FsrReactiveScale { 0.333f };
    CustomOptional<float> FsrShadingScale { 0.5f };
    CustomOptional<float> FsrAccAddPerFrame { 0.333f };
    CustomOptional<float> FsrMinDisOccAcc { 0.0f };

    // FSR4
    // Overrides the FSR 4 support detected for the GPU
    CustomOptional<FSR4Support> Fsr4GpuSupport { FSR4Support::None };
    CustomOptional<uint32_t, NoDefault> Fsr4Preset;
    CustomOptional<FSR4Model, NoDefault> Fsr4Model;
    CustomOptional<bool> Fsr4EnableWatermark { false };
    CustomOptional<bool, SoftDefault> Fsr4DoNotLoadAmdxc64 { false };

    // FSR Common
    CustomOptional<float> FsrVerticalFov { 60.0f };
    CustomOptional<float> FsrHorizontalFov { 0.0f }; // off by default
    CustomOptional<float> FsrCameraNear { 0.1f };
    CustomOptional<float> FsrCameraFar { 100000.0f };
    CustomOptional<bool, SoftDefault> FsrUseFsrInputValues { true };

    // dx11wdx12
    CustomOptional<bool> Dx11DelayedInit { false };
    CustomOptional<bool, SoftDefault> DontUseNTShared { true };

    // vulkanwdx12
    CustomOptional<bool> VulkanUseCopyForInputs { false };
    CustomOptional<bool> VulkanUseCopyForOutput { false };

    // NVAPI Override
    CustomOptional<bool> DisableFlipMetering { false };
    CustomOptional<bool> DisableOTA { false };

    // Spoofing
    CustomOptional<bool, SoftDefault> DxgiSpoofing { true };
    CustomOptional<bool> DxgiFactoryWrapping { false };
    CustomOptional<bool, SoftDefault> StreamlineSpoofing { true };
    CustomOptional<int, NoDefault> DxgiVRAM; // disabled by default
    CustomOptional<bool, SoftDefault> VulkanSpoofing { false };
    CustomOptional<bool, SoftDefault> VulkanExtensionSpoofing { false };
    CustomOptional<int, NoDefault> VulkanVRAM; // disabled by default
    CustomOptional<bool> SpoofHAGS { false };
    CustomOptional<bool> SpoofFeatureLevel { false };
    CustomOptional<uint32_t> SpoofedVendorId { VendorId::Nvidia };
    CustomOptional<uint32_t> SpoofedDeviceId { 0x2684 };
    CustomOptional<uint32_t, NoDefault> TargetVendorId;
    CustomOptional<uint32_t, NoDefault> TargetDeviceId;
    CustomOptional<std::wstring> SpoofedGPUName { L"NVIDIA GeForce RTX 4090" };
    CustomOptional<bool> UESpoofIntelAtomics64 { false };
    CustomOptional<bool> SpoofRegistry { false };
    CustomOptional<bool> SpoofUser32 { false };
    CustomOptional<std::wstring> SpoofedDriver { L"32.0.15.9155" };

    // Plugins
    CustomOptional<std::wstring, NoDefault> PluginPath;
    CustomOptional<bool> LoadSpecialK { false };
    CustomOptional<bool> LoadReShade { false };
    CustomOptional<bool> LoadAsiPlugins { true };
    CustomOptional<int> LateAsiPluginsDelay { 30 };

    // Frame Generation
    CustomOptional<FGInput> FGInput { FGInput::NoFG };
    CustomOptional<FGOutput> FGOutput { FGOutput::NoFG };
    CustomOptional<FGNvngxReplacement> FGNvngxReplacement { FGNvngxReplacement::Nukems };
    CustomOptional<bool> FGDrawUIOverFG { false };
    CustomOptional<bool> FGUIPremultipliedAlpha { true };
    CustomOptional<bool, SoftDefault> FGDisableHudless { false };
    CustomOptional<bool> FGDisableUI { false };
    CustomOptional<bool> FGSkipReset { false };
    CustomOptional<int> FGAllowedFrameAhead { 1 };
    CustomOptional<bool> FGDepthValidNow { false };
    CustomOptional<bool> FGVelocityValidNow { false };
    CustomOptional<bool> FGHudlessValidNow { false };
    CustomOptional<bool> FGOnlyAcceptFirstHudless { false };
    CustomOptional<bool, SoftDefault> FGPreserveSwapChain { true };
    CustomOptional<bool, SoftDefault> FGSkipResizeBuffers { false };
    CustomOptional<bool> FGModifyBufferState { false };
    CustomOptional<bool> FGModifySCIndex { false };
    CustomOptional<float> FGHudCutoff { 0.0f };
    CustomOptional<FrameTimeSource> FTInput { FrameTimeSource::Input };
    CustomOptional<bool> FGReprojectionEnabled { false }; // WIP Not saved or loaded

    // FG overlap, D3D12 with DLSSG via Nvngx as FG Input, or the DLSSG or Flip Meter output. Vulkan with the DLSSG
    // output: anything but Off is DLSSGQueueParallelismMode::eBlockNoClientQueues
    CustomOptional<FGOverlapMode> FGOverlap { FGOverlapMode::Off };
    // Most generated frames of a set the game's next frame runs beside, 0 = no limit
    CustomOptional<int> FGOverlapMaxFrames { 3 };

    // OptiFG
    // Unset (auto) follows the game's DLSSG state when FG Input is DLSSG, use IsFGEnabled() to read
    CustomOptional<bool, SoftDefault> FGEnabled { false };
    CustomOptional<bool> FGUseMutexForSwapchain { true };
    CustomOptional<bool> FGResourceFlip { false };
    CustomOptional<bool> FGResourceFlipOffset { false };
    CustomOptional<bool> FGHudlessFlip { false };
    CustomOptional<bool, SoftDefault> FGAlwaysCaptureFSRFGSwapchain { false };

    CustomOptional<int, NoDefault> FGRectLeft;
    CustomOptional<int, NoDefault> FGRectTop;
    CustomOptional<int, NoDefault> FGRectWidth;
    CustomOptional<int, NoDefault> FGRectHeight;

    // OptiFG - Hudfix
    CustomOptional<bool, SoftDefault> FGDisableHUDFix { false };
    CustomOptional<bool> FGHUDFix { false };
    CustomOptional<int> FGHUDLimit { 1 };
    CustomOptional<bool> FGHUDFixExtended { false };
    CustomOptional<bool> FGHUDFixUITexture { true };
    CustomOptional<bool, NoDefault> FGHUDFixUIUnblend;
    CustomOptional<bool> FGImmediateCapture { false };
    CustomOptional<bool> FGHudfixPersistentBindings { true };
    CustomOptional<bool> FGDontUseSwapchainBuffers { false };
    CustomOptional<bool> FGRelaxedResolutionCheck { false };
    CustomOptional<bool> FGHudfixDisableRTV { false };
    CustomOptional<bool> FGHudfixDisableSRV { false };
    CustomOptional<bool> FGHudfixDisableUAV { false };
    CustomOptional<bool> FGHudfixDisableOM { false };
    CustomOptional<bool> FGHudfixDisableDispatch { false };
    CustomOptional<bool> FGHudfixDisableDI { false };
    CustomOptional<bool> FGHudfixDisableDII { false };
    CustomOptional<bool> FGHudfixDisableSCR { true };
    CustomOptional<bool> FGHudfixDisableSGR { true };

    // OptiFG - Resource Tracking
    CustomOptional<bool> FGAlwaysTrackHeaps { false };
    CustomOptional<bool> FGResourceBlocking { false };
    CustomOptional<bool> FGUseShards { false };

    // OptiFG - DLSS-D Depth scale
    CustomOptional<bool> FGEnableDepthScale { false };
    CustomOptional<float> FGDepthScaleMax { 10000.0f };

    // FSR-FG
    CustomOptional<bool> FGDebugView { false };
    CustomOptional<bool> FGDebugResetLines { false };
    CustomOptional<bool> FGDebugTearLines { false };
    CustomOptional<bool> FGDebugPacingLines { false };
    CustomOptional<bool> FGAsync { false };
    CustomOptional<bool> FGFramePacingTuning { true };
    CustomOptional<float> FGFPTSafetyMarginInMs { 0.01f };
    CustomOptional<float> FGFPTVarianceFactor { 0.3f };
    CustomOptional<bool> FGFPTAllowHybridSpin { false };
    CustomOptional<int> FGFPTHybridSpinTime { 2 };
    CustomOptional<bool> FGFPTAllowWaitForSingleObjectOnFence { false };
    CustomOptional<bool> FSRFGDisableFlipMetering { false };

    CustomOptional<bool> FSRFGSkipConfigForHudless { false };
    CustomOptional<bool> FSRFGSkipDispatchForHudless { false };
    CustomOptional<bool> FSRFGEnableWatermark { false };
    // Custom FFX FG name (misc/CustomProviders.h) used by FSR FG, empty for the regular one
    CustomOptional<std::string, NoDefault> FSRFGProvider;

    // XeFG
    CustomOptional<bool> FGXeFGIgnoreInitChecks { false };
    CustomOptional<int> FGXeFGInterpolationCount { 1 };
    CustomOptional<bool> FGXeFGDynamicMFG { false };          // Count picked up to FGXeFGInterpolationCount
    CustomOptional<float> FGXeFGFramerateTargetDMFG { 0.0f }; // 0 = the FPS limit, else just under the refresh rate
    CustomOptional<int> FGXeFGRoundingDMFG { 1 };             // 0 at most, 1 around, 2 at least the target
    CustomOptional<bool> FGXeFGDynamicAllow1X { true };       // Dynamic MFG may turn frame generation off (1X)
    CustomOptional<bool> FGXeFGTargetAsCapDMFG { false };     // The Dynamic MFG target is also the FPS limit
    CustomOptional<int, NoDefault> FGXeFGOverrideInterpolationCount; // Game's own XeFG (XeFG input), 0 = off
    CustomOptional<bool> FGXeFGUIComposition { false };
    CustomOptional<bool> FGXeFGDepthInverted { true };
    CustomOptional<bool> FGXeFGJitteredMV { false };
    CustomOptional<bool> FGXeFGHighResMV { false };
    CustomOptional<bool> FGXeFGDebugView { false };
    CustomOptional<bool, SoftDefault> FGXeFGForceBorderless { false };

    // DLSSG
    CustomOptional<int> FGDLSSGInterpolationCount { 1 }; // For Opti's own SL instance
    CustomOptional<bool> FGDLSSGUseGamesReflexMarkers { true };
    CustomOptional<int, NoDefault>
        FGDLSSGOverrideInterpolationCount; // For overriding game's value sent to SL, could be Nvngx FG, could be noFG
                                           // but someone just uses real DLSSG
    CustomOptional<bool> FGDLSSGOverrideForceDMFG { false };   // Overrides game's DLSSG mode to Dynamic
    CustomOptional<bool> FGDLSSGForceDMFG { false };           // Overrides Opti's DLSSG mode to Dynamic
    CustomOptional<float> FGDLSSGFramerateTargetDMFG { 0.0f }; // 0.0 means auto-detects the display refresh rate

    // Flip Meter
    CustomOptional<int> FGFlipMeterInterpolationCount { 1 };
    CustomOptional<float> FGFlipMeterTargetFps { 0.0f }; // Constant frame rate output, 0 = off
    // Reprojection
    CustomOptional<ReprojectionFill> ReprojectionFillMode { ReprojectionFill::Image };
    CustomOptional<ReprojectionBlend> ReprojectionEdgeBlend { ReprojectionBlend::Dithering };
    CustomOptional<float> ReprojectionDepthCutoff { 0.1f };
    CustomOptional<uint32_t> ReprojectionCutoffExpand { 1 };
    CustomOptional<bool> ReprojectionLateLatch { true };
    CustomOptional<bool> ReprojectionDirectionCache { true };
    CustomOptional<bool> ReprojectionParallaxAuto { true };   // estimated from the motion vectors
    CustomOptional<float> ReprojectionParallaxScale { 0.0f }; // when not auto, 0 = rotation only
    CustomOptional<bool> ReprojectionThirdPersonDetection { true };
    CustomOptional<ReprojectionSource> ReprojectionSourceMode { ReprojectionSource::Auto };
    CustomOptional<ReprojectionCameraTranslation> ReprojectionTranslationMode { ReprojectionCameraTranslation::Full };
    // Unreal Engine's game thread camera read from memory as the newest camera, auto = in Unreal Engine games
    CustomOptional<bool, NoDefault> ReprojectionUeGameThreadCamera;
    // A game's simulation camera searched for in its memory by value, auto = when the warp follows the game camera, no
    // other source gives it and the render-time camera comes too late
    CustomOptional<bool, NoDefault> ReprojectionCameraScan;
    // Longest wait in the present for a game thread camera newer than the rendered one, ms. auto = a share of the
    // interval between the game thread's cameras (at most 6 ms), 0 = no waiting
    CustomOptional<float, NoDefault> ReprojectionCameraWaitMs;

    // As per
    // https://github.com/artur-graniszewski/dlss-enabler-main/blob/a92464d468eb0d91ae17befa66c6bf6229f20b9f/Utils/DlssgProxy.cpp#L1033
    CustomOptional<uint32_t> NvngxFGDispatchFlags { 0x10000000 }; // IGNORE_UI_TEXTURE
    CustomOptional<bool> NvngxFGShowDebug { false };
    // Create the game's DX12 swapchain through Streamline when using FGInput=NvngxFG, auto = per-game quirk
    CustomOptional<bool, NoDefault> NvngxFGUpgradeSwapchain;

    // fakenvapi
    CustomOptional<bool, SoftDefault> UseFakenvapi { true };
    CustomOptional<LFX1Mode> FN_LatencyFlex1Mode { LFX1Mode::Conservative };
    CustomOptional<ForceReflex> FN_ForceReflex { ForceReflex::InGame };
    CustomOptional<LowLatencyInput> LowLatencyInput { LowLatencyInput::Auto };
    CustomOptional<LowLatencyMode> LowLatencyOutput { LowLatencyMode::Auto };

    // Inputs
    CustomOptional<bool> EnableDlssInputs { true };
    CustomOptional<bool> EnableXeSSInputs { true };
    CustomOptional<bool, SoftDefault> UseFsr2Inputs { true };
    CustomOptional<bool, SoftDefault> UseFsr2Dx11Inputs { false };

    // Genshin Impact DX11 IL2CPP FSR2 takeover (Bridge hook port)
    CustomOptional<bool, SoftDefault> GenshinFsr2Bridge { false };
    // Force Unity transparent queue (hair/wings) to use jittered projection.
    // Patches YuanShen.exe .text — only enable together with a signed DLL.
    CustomOptional<bool, SoftDefault> GenshinTransparentJitter { false };
    // DIAGNOSTIC: force NVSDK_NGX_Parameter_Reset=1 every frame, throwing away
    // temporal history. If head-accessory edge shimmer disappears, the culprit
    // is history reprojection (MV/FOV/jitter mismatch); if it persists, the
    // shimmer is inherent to the jittered low-res rasterization. NEVER ship on.
    CustomOptional<bool, SoftDefault> GenshinForceReset { false };
    // DIAGNOSTIC jitter probe — override the synthesized Halton jitter to test
    // whether jitter mismatch (not history) causes the full-screen shake.
    //   0 = normal synthesized Halton (-halton+0.5)
    //   1 = force (0,0)          -> if shake stops, game has NO jitter / our value caused it
    //   2 = X inverted           -> 3 = Y inverted -> 4 = both (i.e. +halton-0.5)
    //   5 = half amplitude       -> 6 = double amplitude
    CustomOptional<int, SoftDefault> GenshinJitterProbe { 0 };
    // Read the game's real per-frame jitter from FSR2 cb0[112]/[113] (byte 448)
    // instead of synthesizing Halton locally. Removes phase drift. Default true.
    CustomOptional<bool, SoftDefault> GenshinUseCbJitter { true };
    // Genshin forces render scale back to 1.0 on the character screen, then restores
    // the configured scale on exit. Rebuilding the NGX feature for those transient
    // render-size changes costs ~500ms in ReleaseFeature (visible hitch). FFX context
    // is created with maxRenderSize = display size and reads the actual render size
    // per frame from Render.Subrect.Dimensions, so render-only changes need no rebuild.
    // Only output/display size changes still trigger a real Release+Create.
    CustomOptional<bool, SoftDefault> GenshinKeepFeatureOnResize { true };
    // FGInput=Upscaler can reach StartNewFrame() twice in one game frame on the
    // D3D11on12 bridge (Dx11 handle + Dx12 handle). AMD FSR-FG requires a strictly
    // consecutive frameID (2,4,6... breaks its temporal history -> no interpolation).
    // When enabled, collapse repeated StartNewFrame() calls for the same game frame.
    // XeFG is unaffected (it has its own presentId dedup). Default false = upstream behavior.
    CustomOptional<bool, SoftDefault> GenshinFsrFgDedup { false };
    // Genshin FSRFG fallback: when FFX never hands frameGenerationCallback/presentCallback
    // back to the FfxApi hook, invoke the active FSRFG_Dx12 callbacks directly.
    CustomOptional<bool, SoftDefault> GenshinFsrFgDirectCallback { false };
    // Genshin D3D11on12 + AMD HW Flip Meter experiment: while FFX owns presentation
    // through ia_amdextflipmeter, suppress OptiScaler's normal DXGI Present of the
    // interop FG swapchain. Otherwise the generated flips are overwritten by the
    // game-frame Present and the result looks like 60 FPS. Default false = upstream.
    CustomOptional<bool, SoftDefault> GenshinFgSinglePresentOwner { false };
    // Low-frequency FSRFG diagnostics: err-level (guaranteed flush) one-liner every 30
    // frames at StartNewFrame / NextDispatchFrame / Dispatch / PresentCallback. Default false.
    CustomOptional<bool, SoftDefault> GenshinFgDiag { false };
    // How long the game may keep presenting without new frame data before the frame generation is torn
    // down (ffxConfigureDescFrameGeneration enabled=false). The upstream rule is four presents, which on
    // this port means every menu or map transition pays a full Configure(false) plus the Configure(true)
    // when the world resumes - and each of those is a visible hitch. Waiting instead keeps the context
    // alive through short UI transitions, and when a pause is really needed it lands on a static screen
    // rather than during the transition. 0 restores the upstream behaviour.
    CustomOptional<int, SoftDefault> GenshinFgPauseDelayMs { 500 };
    // Genshin D3D11on12 + AMD HW Flip Meter: FSR's ML FG swapchain asks the driver for flip metering
    // (mode 2) but never sends the per-present pacing info (no IAmdExtFlipMeter::Present call at all,
    // verified in the 20261201 logs). The driver then holds flips it cannot pace and the generated
    // frames never make it to the screen, which looks like "FG does nothing" until DisableFlipMetering
    // forces mode 0. When enabled, OptiScaler calls flip meter Present itself for every present of the
    // swapchain FSR's FG swapchain presents on, with the pacing FSR would send. If the driver still
    // cannot pace (window composed by DWM, not covering the output) metering is turned off again so
    // FSR falls back to its own pacing instead of showing 60 FPS. Default false.
    CustomOptional<bool, SoftDefault> GenshinFlipMeterFeed { false };
    // Which flip meter mode to ask the driver for, -1 keeps what FSR asks (2, the DirectCapture
    // pacer). 1 is the KMD flip timer, which paces every generated frame by framesLeft and needs no
    // target QPC at all. 0 turns metering off, the same as DisableFlipMetering. Default -1.
    CustomOptional<int, SoftDefault> GenshinFlipMeterMode { -1 };
    // Fork only. The meter FSR gets is made for the swapchain OptiScaler hands it, and this port has
    // always answered "no pacing info" on it so FSR paces the frames itself. With this on nothing is
    // masked: whatever status the driver answers is passed through untouched, so the log shows whether
    // the driver really holds flips on that swapchain. Diagnostic, default false.
    CustomOptional<bool, SoftDefault> GenshinFlipMeterTrustDriver { false };
    // Fork only. FSR builds the meter for the swapchain it was handed, a wrapper of ours, and the
    // driver has no flips of that object to pace: it answers Ok and holds nothing. With this on the
    // meter is created again for the dxgi swapchain the wrapper presents on, the one whose flips
    // reach the display, so the pacer has something to gate. Off keeps the old binding.
    CustomOptional<bool, SoftDefault> GenshinFlipMeterRealSwapchain { true };
    // Adds 0x10 to the flip meter's supported modes, which is one of the two bits that lift the driver's
    // requirement of the window being the fullscreen app on the display's main plane. A windowed or
    // borderless game never is, and the driver answers such a SetConfig with mode Off. Off by default:
    // it is a bit of the driver's caps whose effect is not documented, so it is a test, not a fix.
    CustomOptional<bool, SoftDefault> GenshinFlipMeterLiftWindow { false };
    // Fork only. FSR presents every flip of an app frame inside one Present call, so the generated
    // frame and the game's frame leave a few hundred microseconds apart while the display gets them
    // one frame time apart (the driver holds the second one). Anything that measures the rate from
    // the spacing of presents or of the frame type markers - the driver's own overlay among them -
    // then reads a rate far above what the display gets. With this on each flip is held on the
    // presenter thread until its own target, the same instant the driver would hold it to, so both
    // the presents and the markers land on the app's rhythm. Test, default false.
    CustomOptional<bool, SoftDefault> GenshinFlipMeterPresentPace { false };
    // Genshin has no low latency API of its own: it never calls Reflex, Anti-Lag 2 or XeLL, so
    // With no input from the game, OptiScaler reports the frame itself: one sleep per present through its
    // own OptiScaler input, and the framework then picks the output this GPU offers - Anti-Lag 2 on AMD,
    // Reflex on Nvidia, XeLL on Intel, the internal limiter as the last resort. This is the path that
    // works on any card; GenshinAntiLag2 below is the AMD only one that drives the driver's extension
    // itself. Default true.
    CustomOptional<bool, SoftDefault> GenshinLowLatencySelfDriven { true };
    // OptiScaler's LowLatencyOutput never starts. It waits for an input to tell it the game's frame
    // boundaries, and with none there is nothing to translate. This drives the driver's own DX11
    // Anti-Lag 2 extension (amdxx64, the API CS2 and other DX11 titles use) directly: one Update per
    // app frame, right after the game's present returned, which is where the driver inserts its delay
    // to release the CPU as late as possible for the next frame. Default false.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2 { false };
    // Anti-Lag 2 needs no frame types of its own on DX11, it only holds the CPU and lets the presents
    // fall where they may, so it can stay on while a frame generation runs. Turn it off to keep the
    // driver out of the way of the FG pacing. Default true.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2WithFG { true };
    // Whether the generated frames are announced to the driver. FFX reads our Anti-Lag 2 context from the
    // frame generation swapchain and calls SetFrameGenFrameType only while this is on, which is the only
    // thing that tells the driver which of the two presents of an app frame is the generated one. Turning
    // it off keeps every other part of Anti-Lag 2 running, so it isolates the tagging from the rest: the
    // driver then sees two presents per app frame it cannot tell apart. Default true.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2FgTagging { true };
    // Whether the framework path also sends MarkEndOfFrameRendering, the SDK's render thread marker that
    // tells the driver the app frame's work is submitted. The frame generation swapchain never sends it,
    // so with this off the driver gets the frame types but no end of frame timing at all. On DX12 it is
    // sent from the flip meter's last flip of an app frame (framesLeft 0, the game's own frame), which is
    // the boundary the driver is missing here. Off by default because it is a variable of its own: turn
    // it on alone to see what it does to the monitor.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2EndOfFrame { false };
    // Whether the frame type of a flip is sent from the presenting thread right before that flip's present,
    // which is where the SDK puts SetFrameGenFrameType, instead of from the frame generation's output path.
    // The driver binds a marker to the next present of the context's swapchain, so a marker sent elsewhere
    // leaves both flips of an app frame counted as game frames: on Radeon's latency monitor that shows as
    // twice the frame rate and a latency of ten frames. Feed this with GenshinAntiLag2OwnMarker off to keep
    // one marker per present. Default false.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2MarkerAtPresent { false };
    // Whether this fork's own frame type marking sends one marker per present or the old pair. One present
    // carries exactly one frame type, so the pair (a generated marker plus a real one on the transition)
    // marks two frames where only one was presented. Measured with the old behaviour: three markers per app
    // frame for two presents, a third of them under 1 ms apart. Default true.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2SingleMarker { true };
    // Whether this fork marks the frame types at all. Off leaves it to the frame generation, which marks
    // the same presents through the swapchain's private data; on marks them twice a frame. Feed this with
    // GenshinAntiLag2FgTagging to get the four combinations of the two marking paths. Default true.
    CustomOptional<bool, SoftDefault> GenshinAntiLag2OwnMarker { true };
    // Prints what the fps overlay actually computes - frame rate, frame time and how many overlay presents
    // the number was derived from - once every two seconds. The readout is 1000 / frameTime with frameTime
    // being the gap between two overlay presents, so a number like 999 says the calls arrive every
    // millisecond; this line tells whether that is the clock or the call count. Default true while it is
    // being chased, costs one log line every two seconds.
    CustomOptional<bool, SoftDefault> GenshinOsdDiag { true };
    // Which of the driver's two Anti-Lag 2 extensions to drive. 2 (DX12, on the device the frames are
    // presented on) is what this port uses: the DX11 extension got S_OK but the driver never held
    // anything, because the DX11 swapchain here is hidden and presented without waiting, so it has no
    // timing the driver could hold a frame against. 1 falls back to it. Default 2.
    CustomOptional<int, SoftDefault> GenshinAntiLag2Mode { 2 };
    // Anti-Lag 2's own framerate limiter, handed to the driver with the enabled state. 0 leaves it off.
    // It is also the only way to get a yes/no out of the driver without its overlay: AL2 answers S_OK
    // whether or not it is doing anything, so a cap that visibly holds the framerate is proof that this
    // process' AL2 state reached the driver, and a cap that changes nothing means it did not.
    CustomOptional<int, SoftDefault> GenshinAntiLag2MaxFps { 0 };
    // In-process FPS cap unlock. Writes the game's framerate cell directly
    // (no code patch), togglable live from the Framerate menu.
    CustomOptional<bool, SoftDefault> GenshinFpsUnlock { false };
    CustomOptional<int, SoftDefault> GenshinFpsUnlockTarget { 120 };
    CustomOptional<bool, SoftDefault> UseFsr2VulkanInputs { false };
    CustomOptional<bool, SoftDefault> Fsr2Pattern { false };
    CustomOptional<bool, SoftDefault> UseFsr3Inputs { true };
    CustomOptional<bool, SoftDefault> Fsr3Pattern { false };
    CustomOptional<bool, SoftDefault> UseFfxInputs { true };
    CustomOptional<bool> EnableHotSwapping { false };
    CustomOptional<bool, SoftDefault> EnableFsr2Inputs { true };
    CustomOptional<bool, SoftDefault> EnableFsr3Inputs { true };
    CustomOptional<bool, SoftDefault> EnableFfxInputs { true };

    // Framerate
    CustomOptional<float> FramerateLimit { 0.0f };

    // HDR
    CustomOptional<bool> ForceHDR { false };
    CustomOptional<bool> UseHDR10 { false };
    CustomOptional<bool> SkipColorSpace { false };

    // V-Sync
    CustomOptional<bool, SoftDefault> OverrideVsync { false };
    CustomOptional<bool, NoDefault> ForceVsync;
    CustomOptional<UINT> VsyncInterval { 0 };
    CustomOptional<int, NoDefault> VulkanPresentMode; // VkPresentModeKHR
    CustomOptional<bool> VsyncThroughVulkan { true }; // D3D games on dxvk/vkd3d-proton

    // Old configs for compat reasons
    CustomOptional<bool, NoDefault> _DONTUSE_Fsr4ForceEnableInt8;

    bool LoadFromPath(const wchar_t* InPath);
    bool SaveIni();
    bool SaveXeFG();

    // Keys that aren't OptiScaler options (plugin settings), kept in the ini as they are
    std::optional<std::string> GetRawValue(const char* section, const char* key);
    void SetRawValue(const char* section, const char* key, const char* value);
    void DeleteRawValue(const char* section, const char* key);
    bool SaveRawValues();

    void CheckUpscalerFiles();

    // FG on/off and interpolation count, following the game's DLSSG state when FGEnabled is unset
    static bool FGCanFollowGame();
    bool FGFollowsGame() const;
    bool IsFGEnabled() const;
    int FGInterpolationCount(int outputCount) const;

    std::vector<std::string> GetConfigLog();

    // The FPS overlay's settings that differ from the defaults as a code, to keep them outside the ini and share
    // them without a file
    std::string ExportOverlaySettings();
    bool ImportOverlaySettings(std::string_view code);

    // A code's settings as text, also a preset: Key=Value separated by ';', keys without the FpsOverlay prefix.
    // What it doesn't list goes back to the default.
    bool ApplyOverlaySettings(std::string_view text);

    static Config* Instance();

  private:
    inline static Config* _config;
    inline static std::vector<std::string> _log;

    std::filesystem::path absoluteFileName;
    std::wstring fileName = L"OptiScaler.ini";

    // Ini sections aren't case sensitive, the folder names neither
    struct NoCaseLess
    {
        bool operator()(const std::string& a, const std::string& b) const { return _stricmp(a.c_str(), b.c_str()) < 0; }
    };

    std::map<std::string, CustomOptional<int>, NoCaseLess> _ffxCustomUpscalerIndex;
    std::mutex _customIndexMutex;

    bool Reload(std::filesystem::path iniPath);

    // The FPS overlay's keys of the Menu section: read when loading the ini, or assigned for a pasted code
    void ReadOverlaySettings(bool assign);
    void WriteOverlaySettings();

    std::optional<std::string> readString(std::string section, std::string key, bool lowercase = false);
    std::optional<std::wstring> readWString(std::string section, std::string key, bool lowercase = false);
    std::optional<float> readFloat(std::string section, std::string key);
    std::optional<int> readInt(std::string section, std::string key);
    std::optional<uint32_t> readUInt(std::string section, std::string key);
    std::optional<bool> readBool(std::string section, std::string key);

    template <typename Enum> std::optional<Enum> readEnum(std::string section, std::string key);
};
