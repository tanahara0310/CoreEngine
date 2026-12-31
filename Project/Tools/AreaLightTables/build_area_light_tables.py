"""面光源の照明に使う表を計算する。

使い方：python build_area_light_tables.py <出力フォルダ>

出力（どちらも 64x64・R16G16B16A16_FLOAT の DDS）
    AreaLightMatrix.dds    つやの分布を余弦の分布へ直す行列の 4 成分
                           （inverse = [[x, 0, y], [0, 1, 0], [z, 0, w]]。面の法線が z、視線が xz 平面）
    AreaLightAmplitude.dds x = つやの強さ（F0 に掛ける）・y = 同（1 - F0 に掛ける）・z = 0
                           w = 地平線の下に隠れる分を引く倍率

表の引き方
    行列・強さ：横 = 粗さ、縦 = sqrt(1 - 法線と視線の内積)
    倍率      ：横 = 光の向きの高さ * 0.5 + 0.5、縦 = 光の向きの長さ（余弦で重み付けした見かけの大きさ）

つやの式は Engine/Assets/Shaders/Include/PBR/PBR.hlsli の CookTorranceBRDF と同じ物を使う。
行列は、余弦の分布を線形に変形した分布（Linearly Transformed Cosines）が、つやの分布といちばん近くなる値を探して決める。
"""
import os
import struct
import sys

import numpy as np

SIZE = 64
MIN_ROUGHNESS = 0.03
FIT_SAMPLES = 40
FIT_ITERATIONS = 90


def distribution(n_dot_h, alpha):
    a2 = alpha * alpha
    d = (1.0 - n_dot_h * n_dot_h) + n_dot_h * n_dot_h * a2
    return a2 / (np.pi * d * d)


def geometry(cosine, roughness):
    k = (roughness + 1.0) ** 2 / 8.0
    return cosine / (cosine * (1.0 - k) + k)


def specular_cosine(view_z, light_z, n_dot_h, roughness):
    """フレネルを除いたつや x 法線と光の内積"""
    value = distribution(n_dot_h, roughness**2) * geometry(view_z, roughness) * geometry(
        np.maximum(light_z, 1.0e-6), roughness) / (4.0 * view_z)
    return np.where(light_z > 0.0, value, 0.0)


def grid(count):
    u = (np.arange(count) + 0.5) / count
    a, b = np.meshgrid(u, u, indexing="ij")
    return a.ravel()[None, :], b.ravel()[None, :]


def reflect_samples(view, roughness, u1, u2):
    """つやの分布に合わせて光の向きを選ぶ（view: [B,3] / 戻り値の各成分: [B,S]）"""
    alpha = roughness**2
    cos_h = np.sqrt((1.0 - u1) / (1.0 + (alpha * alpha - 1.0) * u1))
    sin_h = np.sqrt(np.maximum(1.0 - cos_h**2, 0.0))
    phi = 2.0 * np.pi * u2
    hx, hy, hz = sin_h * np.cos(phi), sin_h * np.sin(phi), cos_h
    v_dot_h = view[:, :1] * hx + view[:, 2:3] * hz
    light = np.stack([2.0 * v_dot_h * hx - view[:, :1], 2.0 * v_dot_h * hy, 2.0 * v_dot_h * hz - view[:, 2:3]])
    return light, hz, v_dot_h


def reflect_pdf(n_dot_h, v_dot_h, roughness):
    return distribution(n_dot_h, roughness**2) * n_dot_h / (4.0 * np.maximum(v_dot_h, 1.0e-6))


def half_vector_terms(view, light):
    h = light + np.stack([view[:, :1] * np.ones_like(light[0]), np.zeros_like(light[0]), view[:, 2:3] * np.ones_like(light[0])])
    length = np.sqrt((h * h).sum(axis=0))
    h = h / np.maximum(length, 1.0e-9)
    v_dot_h = view[:, :1] * h[0] + view[:, 2:3] * h[2]
    return np.clip(h[2], 0.0, 1.0), v_dot_h


def average_terms(view, roughness):
    """つやの強さ 2 つと、平均の向き"""
    u1, u2 = grid(256)
    light, n_dot_h, v_dot_h = reflect_samples(view, roughness, u1, u2)
    value = specular_cosine(view[:, 2:3], light[2], n_dot_h, roughness)
    pdf = reflect_pdf(n_dot_h, v_dot_h, roughness)
    weight = np.where(v_dot_h > 0.0, value / np.maximum(pdf, 1.0e-20), 0.0)
    amplitude = weight.mean(axis=1)
    fresnel = (weight * np.clip(1.0 - v_dot_h, 0.0, 1.0) ** 5).mean(axis=1)
    direction = np.stack([(weight * light[0]).mean(axis=1), np.zeros(len(view)), (weight * light[2]).mean(axis=1)], axis=1)
    direction /= np.linalg.norm(direction, axis=1, keepdims=True)
    return amplitude, fresnel, direction


def make_matrix(params, direction, alpha):
    """探す値 3 つから、余弦の分布をつやの分布へ変形する行列 [B,3,3] を作る"""
    m11, m22, m13 = np.exp(params[:, 0]), np.exp(params[:, 1]), params[:, 2] * alpha
    zeros, ones = np.zeros_like(m11), np.ones_like(m11)
    local = np.stack([np.stack([m11, zeros, m13], 1), np.stack([zeros, m22, zeros], 1), np.stack([zeros, zeros, ones], 1)], 1)
    x = np.stack([direction[:, 2], zeros, -direction[:, 0]], 1)
    y = np.stack([zeros, ones, zeros], 1)
    return np.stack([x, y, direction], axis=2) @ local


def cosine_pdf(inverse, determinant, light):
    v = np.einsum("bij,jbs->ibs", inverse, light)
    length = np.sqrt((v * v).sum(axis=0))
    return np.maximum(v[2], 0.0) / np.pi * determinant[:, None] / np.maximum(length**4, 1.0e-30)


def fit_error(params, direction, view, roughness, amplitude, samples):
    alpha = roughness[:, 0] ** 2
    matrix = make_matrix(params, direction, alpha)
    inverse = np.linalg.inv(matrix)
    determinant = np.abs(np.linalg.det(inverse))
    cosine, (light_b, value_b, pdf_b) = samples
    light_a = np.einsum("bij,js->ibs", matrix, cosine)
    light_a = light_a / np.sqrt((light_a * light_a).sum(axis=0))
    error = 0.0
    for light, known in ((light_a, None), (light_b, (value_b, pdf_b))):
        fitted = cosine_pdf(inverse, determinant, light)
        if known is None:
            n_dot_h, v_dot_h = half_vector_terms(view, light)
            value = specular_cosine(view[:, 2:3], light[2], n_dot_h, roughness)
            pdf = reflect_pdf(n_dot_h, v_dot_h, roughness)
        else:
            value, pdf = known
        difference = np.abs(value / amplitude[:, None] - fitted)
        error = error + (difference**3 / np.maximum(fitted + pdf, 1.0e-20)).mean(axis=1)
    return error


def minimize(function, start, step):
    """同時に何組も解く、滑降シンプレックス法"""
    batch, dims = start.shape
    points = np.repeat(start[:, None, :], dims + 1, axis=1)
    for i in range(dims):
        points[:, i + 1, i] += step[i]
    values = np.stack([function(points[:, i]) for i in range(dims + 1)], axis=1)
    rows = np.arange(batch)
    for _ in range(FIT_ITERATIONS):
        order = np.argsort(values, axis=1)
        points = np.take_along_axis(points, order[:, :, None], axis=1)
        values = np.take_along_axis(values, order, axis=1)
        center = points[:, :-1].mean(axis=1)
        worst = points[:, -1]
        candidates = [center + s * (center - worst) for s in (1.0, 2.0, 0.5, -0.5)]
        results = np.stack([function(c) for c in candidates], axis=1)
        best = np.argmin(results, axis=1)
        improved = results[rows, best] < values[:, -1]
        chosen = np.stack(candidates, axis=1)[rows, best]
        points[improved, -1] = chosen[improved]
        values[improved, -1] = results[rows, best][improved]
        if not improved.all():
            shrunk = points[:, :1] + 0.5 * (points - points[:, :1])
            shrunk_values = np.stack([values[:, 0]] + [function(shrunk[:, i]) for i in range(1, dims + 1)], axis=1)
            points[~improved] = shrunk[~improved]
            values[~improved] = shrunk_values[~improved]
    return points[rows, np.argmin(values, axis=1)]


def fit_tables():
    roughness = np.maximum(np.arange(SIZE) / (SIZE - 1.0), MIN_ROUGHNESS)[:, None]
    alpha = roughness[:, 0] ** 2
    u1, u2 = grid(FIT_SAMPLES)
    radius, phi = np.sqrt(u1[0]), 2.0 * np.pi * u2[0]
    cosine = np.stack([radius * np.cos(phi), radius * np.sin(phi), np.sqrt(1.0 - u1[0])])
    matrix_table = np.zeros((SIZE, SIZE, 4))
    amplitude_table = np.zeros((SIZE, SIZE, 2))
    params = np.stack([np.log(np.minimum(alpha * 1.2, 1.0)), np.log(np.minimum(alpha * 1.2, 1.0)), np.zeros(SIZE)], axis=1)
    for row in range(SIZE):
        cos_view = max(1.0 - (row / (SIZE - 1.0)) ** 2, 1.0e-3)
        view = np.tile([np.sqrt(1.0 - cos_view**2), 0.0, cos_view], (SIZE, 1))
        amplitude, fresnel, direction = average_terms(view, roughness)
        if row == 0:
            direction = np.tile([0.0, 0.0, 1.0], (SIZE, 1))
        light_b, n_dot_h, v_dot_h = reflect_samples(view, roughness, u1, u2)
        value_b = specular_cosine(view[:, 2:3], light_b[2], n_dot_h, roughness)
        pdf_b = np.where(v_dot_h > 0.0, reflect_pdf(n_dot_h, v_dot_h, roughness), 1.0e20)
        samples = (cosine, (light_b, value_b, pdf_b))

        def function(p):
            q = p.copy()
            if row == 0:
                q[:, 1], q[:, 2] = q[:, 0], 0.0
            return fit_error(q, direction, view, roughness, amplitude, samples)

        params = minimize(function, params, (0.15, 0.15, 0.15))
        if row == 0:
            params[:, 1], params[:, 2] = params[:, 0], 0.0
        inverse = np.linalg.inv(make_matrix(params, direction, alpha))
        inverse /= inverse[:, 1:2, 1:2]
        matrix_table[row] = np.stack([inverse[:, 0, 0], inverse[:, 0, 2], inverse[:, 2, 0], inverse[:, 2, 2]], axis=1)
        amplitude_table[row] = np.stack([amplitude, fresnel], axis=1)
        if row % 8 == 0:
            print(f"row {row}/{SIZE}", flush=True)
    return matrix_table, amplitude_table


def horizon_table():
    """球の見かけの大きさのうち、地平線の上に出ている分の割合"""
    table = np.zeros((SIZE, SIZE))
    height = np.linspace(-1.0, 1.0, SIZE)[:, None, None]
    ring = (np.arange(256) + 0.5) / 256.0
    phi = (np.arange(256) + 0.5) / 256.0 * np.pi
    for row in range(SIZE):
        sin2 = max(row / (SIZE - 1.0), 1.0e-5)
        cos_cap = np.sqrt(1.0 - min(sin2, 1.0))
        z = 1.0 - ring * (1.0 - cos_cap)
        s = np.sqrt(np.maximum(1.0 - z * z, 0.0))
        up = height * z[None, :, None] + np.sqrt(np.maximum(1.0 - height**2, 0.0)) * s[None, :, None] * np.cos(phi)[None, None, :]
        table[row] = np.maximum(up, 0.0).mean(axis=(1, 2)) * 2.0 * (1.0 - cos_cap) / sin2
    return table


def edge_coefficients():
    """acos(x) / sqrt(1 - x^2)（0 <= x <= 1）の多項式の係数"""
    x = np.cos(np.linspace(1.0e-4, np.pi / 2.0, 20001))
    y = np.arccos(x) / np.sqrt(1.0 - x * x)
    c = np.polynomial.chebyshev.Chebyshev.fit(x, y, 6, domain=[0.0, 1.0]).convert(kind=np.polynomial.Polynomial)
    return c.coef, np.abs(c(x) - y).max()


def write_dds(path, pixels):
    height, width, _ = pixels.shape
    header = struct.pack("<4s7I44x", b"DDS ", 124, 0x100F, height, width, width * 8, 0, 1)
    header += struct.pack("<2I4s5I", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    header += struct.pack("<5I", 0x1000, 0, 0, 0, 0)
    header += struct.pack("<5I", 10, 3, 0, 1, 0)
    with open(path, "wb") as file:
        file.write(header + pixels.astype("<f2").tobytes())


def main():
    folder = sys.argv[1]
    os.makedirs(folder, exist_ok=True)
    coefficients, error = edge_coefficients()
    print("edge:", ", ".join(f"{c:.8g}" for c in coefficients), "max error", error)
    matrix, amplitude = fit_tables()
    horizon = horizon_table()
    write_dds(os.path.join(folder, "AreaLightMatrix.dds"), matrix)
    write_dds(os.path.join(folder, "AreaLightAmplitude.dds"),
        np.concatenate([amplitude, np.zeros((SIZE, SIZE, 1)), horizon[:, :, None]], axis=2))


if __name__ == "__main__":
    main()
