using namespace CoreEngine;

// 決まった間隔で、この場所から外へ、タグの付いた布を全部吹き飛ばす
[DisplayName("試験：布を吹き飛ばす")]
class ClothBlastProbe : ScriptComponent
{
    [Tooltip("吹き飛ばす布に付けたタグ")]
    string clothTag = "Cloth";

    [Range(0.5f, 10.0f)] [Tooltip("吹き飛ばす間隔 [s]")]
    float interval = 3.0f;

    [Range(0.1f, 10.0f)] [Tooltip("届く距離 [m]")]
    float radius = 2.0f;

    [Range(-20.0f, 20.0f)] [Tooltip("中心で足す速さ [m/s]。負なら吸い寄せる")]
    float speed = 8.0f;

    private float time_ = 0.0f;
    private Vector3 size_;

    void Start()
    {
        size_ = owner.transform.scale;
    }

    // 1 回吹き飛ばす（試験からも呼ぶ）
    void Blast()
    {
        array<GameObject@>@ cloths = owner.FindObjectsWithTag(clothTag);
        for (uint i = 0; i < cloths.length(); ++i) {
            cloths[i].cloth.AddImpulse(owner.transform.position, radius, speed);
        }
        time_ = 0.0f;
    }

    void Update()
    {
        time_ += Time::DeltaTime();
        if (time_ >= interval) {
            Blast();
        }
        // 吹き飛ばした直後だけ、印の玉を膨らませる
        const float swell = 1.0f + 3.0f * Max(1.0f - time_ / 0.25f, 0.0f);
        owner.transform.scale = size_ * swell;
    }
}
