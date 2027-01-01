#pragma once

#include "i18n.h"

// Keep the editor's additional strings local; use existing translations for
// shared captions, units, gate modes and grid diagnostics in every language.
inline QString gateText(const QString &en)
{
    static const QHash<QString, QString> zh = {
        {"Time gate editor", "时间门编辑器"},
        {"Start", "起点"}, {"Stop", "终点"}, {"Center", "中心"}, {"Span", "跨度"},
        {"Apply gate", "应用时间门"}, {"Cancel", "取消"},
        {"Before gate", "门前响应"}, {"After gate", "门控预览"},
        {"Reflection · c × VF × t / 2", "反射 · c × VF × t / 2"},
        {"Transmission · c × VF × t", "传输 · c × VF × t"},
        {"Drag either edge. Delays wrap every T = 1/Δf = %1 ns. Sample step: %2 ns.",
         "拖动两侧边界调整时间门。延迟每隔 T = 1/Δf = %1 ns 回绕一次。采样间隔：%2 ns。"},
        {"Resampled grid", "已重采样"},
        {"Full period: all samples pass; the window is ignored.", "覆盖整个周期：全部通过，不使用窗函数。"},
        {"Full period: all samples are rejected; the window is ignored.", "覆盖整个周期：全部抑制，不使用窗函数。"},
        {"Gate wraps around the displayed period.", "时间门已按显示周期回绕。"},
        {"No active sample in this window. Widen the gate or move an edge.",
         "窗内没有有效采样点，请加宽时间门或移动边界。"},
        {"Gate endpoints must be between 0 and 1,000,000,000 ns.", "起点与终点须在 0 至 1,000,000,000 ns 之间。"},
        {"Invalid velocity factor (expected 0 < VF ≤ 1).", "速度因子无效（应满足 0 < VF ≤ 1）。"},
        {"Select a gate window.", "请选择门窗函数。"},
        {"time gate requires at least two sweep points", "时间门至少需要两个扫频点。"},
        {"time gate channel must be 0 (S11), 1 (S21), 2 (S12) or 3 (S22)", "时间门通道必须为 S11、S21、S12 或 S22。"},
        {"time gate padFactor must be between 1 and 64", "补零倍数须在 1 至 64 之间。"},
        {"time gate transform exceeds the supported FFT size", "时间门 FFT 超过支持的点数上限。"},
        {"time gate frequency step is invalid", "时间门频率步进无效。"},
        {"time gate selected channel contains a non-finite value", "所选通道包含非有限值。"},
        {"time gate inverse FFT failed", "时间门逆 FFT 失败。"},
        {"time gate forward FFT failed", "时间门正向 FFT 失败。"},
        {"time gate produced a non-finite result", "时间门结果含有非有限值。"}
    };
    return language() == Lang::Zh && zh.contains(en) ? zh.value(en) : trx(en);
}
