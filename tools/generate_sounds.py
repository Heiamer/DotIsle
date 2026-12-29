"""Reproducible original Pure-Dew & Felt-Celesta physical-modeled UI cues.

全新 6.0.2 纯净声学体系：
- 彻底剔除旧版固定延迟梳状滤波（金属桶味）、tanh 削波失真与硬编码 2950Hz 杂音瞬态；
- 采用物理自然泛音收敛模型：高次泛音按 2.8x~5.0x 快速衰减，起音清透灵动、尾韵收敛为温润纯基频；
- 全程线性无失真叠加 + 半正弦平滑包络 + 微失谐丝绒光泽（1.2~2.2 cents），久听不腻、零刺耳高频、零起止爆音；
- 默认通知音（notification-soft.wav）采用清澈灵动的 F5 -> C6 纯五度白瓷水韵双音，轻快高级。
"""
from pathlib import Path
import json
import math
import struct
import wave

RATE = 44100
ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "Assets/Sounds"

# 标准十二平均律音高（Hz）
C4 = 261.6256
D4 = 293.6648
E4 = 329.6276
F4 = 349.2282
G4 = 391.9954
A4 = 440.0000
B4 = 493.8833
C5 = 523.2511
D5 = 587.3295
E5 = 659.2551
F5 = 698.4565
G5 = 783.9909
A5 = 880.0000
B5 = 987.7666
C6 = 1046.5023
D6 = 1174.6591
E6 = 1318.5102

# 五种纯净零失真物理声学模型：(频率比, 振幅权重, 泛音阻尼倍数, 初始相位)
# 泛音阻尼倍数 >= 2.5，确保每次发声起音有精致质感、尾音迅速收敛为丝滑纯净基频。
MODELS = {
    # 白瓷水韵钢片琴（默认通知主音色）：通透纯净、轻盈高级、毫无电子感
    "dew_celesta": [
        (1.000, 1.00, 1.00, 0.00),
        (2.000, 0.19, 2.80, 0.12),
        (3.000, 0.045, 4.60, 0.40),
    ],
    # 晶露玻璃铃：剔透星辉质感，轻微非谐高泛音一闪即逝，尾音纯澈
    "crystal_bell": [
        (1.000, 1.00, 1.00, 0.00),
        (2.000, 0.22, 2.30, 0.18),
        (2.998, 0.08, 3.80, 0.55),
        (4.002, 0.025, 5.80, 1.05),
    ],
    # 温润毛毡马林巴：圆润有弹性的木键共鸣，适合提醒与连接反馈
    "felt_marimba": [
        (1.000, 1.00, 1.00, 0.00),
        (2.000, 0.12, 2.60, 0.25),
        (3.980, 0.11, 5.20, 0.60),
    ],
    # 拟真露珠气泡：极纯正弦滑音 + 微弱二次泛音，清脆 Q 弹
    "pure_droplet": [
        (1.000, 1.00, 1.00, 0.00),
        (2.008, 0.06, 4.00, 0.20),
    ],
    # 极简胡桃木轻叩：暖厚干脆的木质触感，无刺耳高频
    "warm_wood": [
        (1.000, 1.00, 1.00, 0.00),
        (1.580, 0.24, 3.20, 0.45),
        (2.640, 0.07, 5.60, 0.95),
    ],
}

# 每款音色规格：(时长ms, 模型, 丝绒微失谐cents, 低通截止Hz, 音符列表)
# 音符元组：(freq, start_s, decay_s, level, sweep_semitones, attack_s)
SPECS = {
    # 柔点（默认应用通知音）：清澈灵动的 F5 -> C6 纯五度白瓷水韵双音，轻盈悦耳、高级耐听
    "notification-soft.wav": (
        380,
        "dew_celesta",
        1.4,
        5200.0,
        [
            (F5, 0.000, 0.092, 0.80, 0.0, 0.0055),
            (C6, 0.072, 0.128, 1.00, 0.0, 0.0055),
            (A5, 0.072, 0.088, 0.22, 0.0, 0.0070),
        ],
    ),
    # 澄光（清透晶铃通知音）：D5 -> A5 -> D6 透明露珠轻跃，晶莹不刺耳
    "notification-glass.wav": (
        390,
        "crystal_bell",
        1.8,
        5800.0,
        [
            (D5, 0.000, 0.085, 0.72, 0.0, 0.0045),
            (A5, 0.064, 0.115, 0.96, 0.0, 0.0045),
            (D6, 0.126, 0.110, 0.34, 0.0, 0.0050),
        ],
    ),
    # 轻铃（待办提醒）：温暖上扬三音小铃（E5 -> G5 -> B5 + 轻柔 E5 低垫）
    "todo-bell.wav": (
        385,
        "crystal_bell",
        1.9,
        5600.0,
        [
            (E5, 0.000, 0.095, 0.72, 0.0, 0.0050),
            (G5, 0.062, 0.098, 0.82, 0.0, 0.0050),
            (B5, 0.124, 0.125, 0.92, 0.0, 0.0055),
        ],
    ),
    # 相遇（设备连接）：干脆圆润的毛毡马林巴双击确认（G4 -> D5 -> G5）
    "device-connect.wav": (
        310,
        "felt_marimba",
        1.3,
        4800.0,
        [
            (G4, 0.000, 0.062, 0.74, 0.0, 0.0038),
            (D5, 0.064, 0.096, 0.96, 0.0, 0.0038),
            (G5, 0.068, 0.072, 0.30, 0.0, 0.0045),
        ],
    ),
    # 气泡：灵动清脆的水珠轻弹上扬（自然球腔共振滑音）
    "bubble.wav": (
        215,
        "pure_droplet",
        0.9,
        4600.0,
        [
            (G4 * 1.02, 0.000, 0.056, 1.00, 8.0, 0.0035),
            (G5 * 1.02, 0.026, 0.042, 0.22, 4.5, 0.0040),
        ],
    ),
    # 花开：柔和治愈 CMaj9 钢片琴琶音绽放（C5 -> E5 -> G5 -> B5）
    "bloom.wav": (
        395,
        "dew_celesta",
        2.0,
        5000.0,
        [
            (C5, 0.000, 0.115, 0.70, 0.0, 0.0060),
            (E5, 0.050, 0.110, 0.76, 0.0, 0.0055),
            (G5, 0.100, 0.112, 0.88, 0.0, 0.0055),
            (B5, 0.150, 0.120, 0.64, 0.0, 0.0060),
        ],
    ),
    # 涟漪：静水微漾下行回声（A5 -> E5 -> C5）
    "ripple.wav": (
        375,
        "dew_celesta",
        1.8,
        5200.0,
        [
            (A5, 0.000, 0.092, 0.92, 0.0, 0.0050),
            (E5, 0.082, 0.095, 0.64, 0.0, 0.0055),
            (C5, 0.164, 0.098, 0.42, 0.0, 0.0060),
        ],
    ),
    # 微风：轻柔丝滑缓入温暖和弦（F4 + C5 + G5 + A5）
    "breeze.wav": (
        365,
        "dew_celesta",
        2.2,
        3900.0,
        [
            (F4, 0.000, 0.130, 0.62, 0.0, 0.0220),
            (C5, 0.022, 0.125, 0.78, 0.0, 0.0240),
            (G5, 0.044, 0.115, 0.56, 0.0, 0.0260),
            (A5, 0.068, 0.105, 0.34, 0.0, 0.0280),
        ],
    ),
    # 木语：极简温润胡桃木双轻叩，干净克制
    "wood.wav": (
        215,
        "warm_wood",
        0.6,
        3400.0,
        [
            (E4 * 0.96, 0.000, 0.038, 0.96, -1.0, 0.0024),
            (B4 * 0.96, 0.064, 0.036, 0.66, -0.6, 0.0024),
        ],
    ),
    # 上扬：毛毡马林巴明快三音阶梯（D5 -> F#5/G5 -> A5 -> D6）
    "rise.wav": (
        355,
        "felt_marimba",
        1.4,
        5200.0,
        [
            (D5, 0.000, 0.064, 0.70, 0.0, 0.0038),
            (G5, 0.058, 0.068, 0.80, 0.0, 0.0038),
            (A5, 0.116, 0.078, 0.92, 0.0, 0.0040),
            (D6, 0.174, 0.095, 0.72, 0.0, 0.0042),
        ],
    ),
    # 落点：温润下行收束（A5 -> E5 -> C5）
    "drop.wav": (
        295,
        "felt_marimba",
        1.2,
        4200.0,
        [
            (A5, 0.000, 0.056, 0.72, 0.0, 0.0038),
            (E5, 0.058, 0.064, 0.82, 0.0, 0.0040),
            (C5, 0.116, 0.092, 0.96, -0.25, 0.0042),
        ],
    ),
    # 和鸣（番茄钟/计时完成）：澄澈治愈 Fmaj9 宽广落音（F4 -> C5 -> E5 -> A5 -> C6）
    "finish.wav": (
        395,
        "dew_celesta",
        2.1,
        5400.0,
        [
            (F4, 0.000, 0.145, 0.58, 0.0, 0.0060),
            (C5, 0.036, 0.138, 0.76, 0.0, 0.0055),
            (E5, 0.072, 0.130, 0.74, 0.0, 0.0055),
            (A5, 0.108, 0.125, 0.78, 0.0, 0.0055),
            (C6, 0.146, 0.118, 0.56, 0.0, 0.0060),
        ],
    ),
}


def biquad_lowpass(samples, cutoff_hz: float, q: float = 0.707):
    """二阶 Butterworth 暖色低通滤波器，柔和修剪多余极高频。"""
    w0 = 2.0 * math.pi * min(cutoff_hz, RATE * 0.45) / RATE
    cos_w0 = math.cos(w0)
    sin_w0 = math.sin(w0)
    alpha = sin_w0 / (2.0 * q)
    b0 = (1.0 - cos_w0) * 0.5
    b1 = 1.0 - cos_w0
    b2 = (1.0 - cos_w0) * 0.5
    a0 = 1.0 + alpha
    a1 = -2.0 * cos_w0
    a2 = 1.0 - alpha
    b0 /= a0
    b1 /= a0
    b2 /= a0
    a1 /= a0
    a2 /= a0

    out = [0.0] * len(samples)
    x1 = x2 = y1 = y2 = 0.0
    for i, x0 in enumerate(samples):
        y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        out[i] = y0
        x2, x1 = x1, x0
        y2, y1 = y1, y0
    return out


def biquad_highpass(samples, cutoff_hz: float = 110.0, q: float = 0.707):
    """轻柔一阶等效高通滤除超低频直流与闷浑底噪，让通知音在笔记本扬声器上也清澈透亮。"""
    w0 = 2.0 * math.pi * cutoff_hz / RATE
    cos_w0 = math.cos(w0)
    sin_w0 = math.sin(w0)
    alpha = sin_w0 / (2.0 * q)
    b0 = (1.0 + cos_w0) * 0.5
    b1 = -(1.0 + cos_w0)
    b2 = (1.0 + cos_w0) * 0.5
    a0 = 1.0 + alpha
    a1 = -2.0 * cos_w0
    a2 = 1.0 - alpha
    b0 /= a0
    b1 /= a0
    b2 /= a0
    a1 /= a0
    a2 /= a0

    out = [0.0] * len(samples)
    x1 = x2 = y1 = y2 = 0.0
    for i, x0 in enumerate(samples):
        y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        out[i] = y0
        x2, x1 = x1, x0
        y2, y1 = y1, y0
    return out


def synth(ms: int, model_name: str, shimmer_cents: float, cutoff_hz: float, notes):
    n = round(ms * RATE / 1000)
    total_sec = ms / 1000.0
    modes = MODELS[model_name]
    detune_hi = 2.0 ** (shimmer_cents / 1200.0)
    detune_lo = 2.0 ** (-shimmer_cents / 1200.0)

    dry = [0.0] * n
    for idx in range(n):
        t = idx / RATE
        v = 0.0
        for freq, start, decay, level, sweep, attack_s in notes:
            u = t - start
            if u < 0.0:
                continue
            # 半正弦 S 曲线平滑起音，彻底消除起音咔哒杂音
            if u < attack_s:
                attack = 0.5 * (1.0 - math.cos(math.pi * u / attack_s))
            else:
                attack = 1.0
            env = attack * math.exp(-u / decay)
            if env < 1e-6:
                continue

            if sweep != 0.0:
                sweep_term = (2.0 ** (sweep / 12.0) - 1.0) * 0.022 * (1.0 - math.exp(-u / 0.022))
                base_phase = 2.0 * math.pi * freq * (u + sweep_term)
            else:
                base_phase = 2.0 * math.pi * freq * u

            tone = 0.0
            for ratio, m_weight, m_damp, ph0 in modes:
                m_env = math.exp(-u * (m_damp - 1.0) / max(decay, 0.02))
                p = base_phase * ratio + ph0
                if ratio <= 1.05 and shimmer_cents > 0.0:
                    # 极微弱双声丝绒微失谐，营造空气润泽感而绝不产生颤音或金属味
                    part = 0.52 * math.sin(p * detune_hi) + 0.48 * math.sin(p * detune_lo + 0.14)
                else:
                    part = math.sin(p)
                tone += m_weight * m_env * part

            v += level * env * tone
        dry[idx] = v

    # 纯净线性高通去闷 + 暖色低通修边（零 tanh 削波、零金属梳状反射）
    clean = biquad_lowpass(biquad_highpass(dry, 110.0), cutoff_hz)

    # 严格起止平滑窗：前 2ms 平滑淡入，末尾 48ms 余弦平滑收尾，首尾精确归零
    fade_in = max(1, round(0.002 * RATE))
    fade_out_sec = min(0.048, total_sec * 0.22)
    for i in range(n):
        t = i / RATE
        if i < fade_in:
            k = i / fade_in
            clean[i] *= 0.5 * (1.0 - math.cos(math.pi * k))
        rem = total_sec - t
        if rem < fade_out_sec:
            r = max(0.0, min(1.0, rem / fade_out_sec))
            clean[i] *= 0.5 * (1.0 - math.cos(math.pi * r))

    peak_raw = max(abs(x) for x in clean) or 1.0
    # 归一化至 -10.5 dBFS（在用户默认 35% 音量下依然清澈动听而不尖锐）
    target_peak = 0.298 * 32767.0
    samples = [round(x / peak_raw * target_peak) for x in clean]
    samples[0] = 0
    samples[-1] = 0
    return samples


def write_wav(path: Path, samples):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(struct.pack("<" + "h" * len(samples), *samples))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    report = []
    for name, (ms, model_name, shimmer, cutoff_hz, notes) in SPECS.items():
        samples = synth(ms, model_name, shimmer, cutoff_hz, notes)
        write_wav(OUT / name, samples)
        peak = max(abs(v) for v in samples)
        rms = math.sqrt(sum(v * v for v in samples) / len(samples))
        report.append(
            {
                "file": name,
                "model": model_name,
                "milliseconds": round(len(samples) * 1000.0 / RATE, 3),
                "samples": len(samples),
                "peakDbfs": round(20.0 * math.log10(peak / 32768.0), 2),
                "rmsDbfs": round(20.0 * math.log10(max(rms, 1e-9) / 32768.0), 2),
                "start": samples[0],
                "end": samples[-1],
            }
        )
    print(json.dumps({"success": True, "cues": report}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
