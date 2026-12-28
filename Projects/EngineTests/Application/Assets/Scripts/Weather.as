using namespace CoreEngine;

// 晴れと雨を切り替える。雨の日は、雲を増やし、霧を薄く出す
[DisplayName("天気")]
class Weather : ScriptComponent
{
    [Tooltip("天気が変わりきるまでの秒数")]
    float changeSeconds = 10.0f;

    [Tooltip("雨の強さ（0〜1）")]
    float rainAmount = 0.8f;

    [Tooltip("雨の日の雲の量（0〜1）")]
    float rainyCloud = 0.95f;

    [Tooltip("雨の日の霧の濃さ")]
    float rainyFog = 0.012f;

    private bool rainy_ = false;
    private float blend_ = 0.0f;
    private float sunnyCloud_ = 0.0f;
    private float sunnyFog_ = 0.0f;

    void Start()
    {
        // シーンの雲と霧を、晴れの日の値として覚える
        sunnyCloud_ = CVar::GetFloat("r.Cloud.GlobalCoverage");
        sunnyFog_ = CVar::GetBool("r.Fog.Enabled") ? CVar::GetFloat("r.Fog.Density") : 0.0f;
        CVar::SetBool("r.Fog.Enabled", true);
        Rain::SetAmount(0.0f);
        Rain::SetWetness(0.0f, 0.0f);
        ApplySky();
    }

    void Update()
    {
        if (Input::IsActionTriggered(InputAction::Interact)) {
            SetRainy(!rainy_);
        }

        // 雲と霧を、今の天気へ少しずつ近づける
        float step = Time::DeltaTime() / Max(changeSeconds, 0.01f);
        blend_ = Clamp(blend_ + (rainy_ ? step : -step), 0.0f, 1.0f);
        ApplySky();
    }

    // 天気を変える（ほかのスクリプトからも呼べる）
    void SetRainy(bool rainy)
    {
        rainy_ = rainy;
        Rain::SetAmount(rainy ? rainAmount : 0.0f, changeSeconds);
    }

    private void ApplySky()
    {
        CVar::SetFloat("r.Cloud.GlobalCoverage", Lerp(sunnyCloud_, rainyCloud, blend_));
        CVar::SetFloat("r.Fog.Density", Lerp(sunnyFog_, rainyFog, blend_));
    }
}
