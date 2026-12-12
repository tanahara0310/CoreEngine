using namespace CoreEngine;

// 照り返しの試験：材質の光る色を「ベースカラー × 強さ」にする
[DisplayName("試験：光る球")]
class GlowProbe : ScriptComponent
{
    [Tooltip("光る強さ（ベースカラーに掛ける。0 で消える）")]
    float intensity = 8.0f;

    void Start()
    {
        Apply();
    }

    void SetIntensity(float value)
    {
        intensity = value;
        Apply();
        Log("GlowProbe: 光る強さ " + formatFloat(value, "", 0, 2));
    }

    private void Apply()
    {
        Material@ material = owner.material;
        if (material is null) {
            return;
        }
        const Vector4 color = material.color;
        material.emissive = Vector4(color.x * intensity, color.y * intensity, color.z * intensity, 1.0f);
    }
}
