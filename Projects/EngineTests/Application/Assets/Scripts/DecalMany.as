using namespace CoreEngine;

// 大量のデカールの試験：始めたときに、奥の壁・床・箱へ count 枚のデカールを並べる。
// 位置・大きさ・向き・色・重ねる順は seed から決まり、何度始めても同じ並びになる。
// Rebuild は命令の口の script.call から呼び、枚数を変えて並べ直す
[DisplayName("試験：大量のデカール")]
class DecalMany : ScriptComponent
{
    [Tooltip("並べる枚数")]
    int count = 1000;

    [Tooltip("並びを決める数")]
    int seed = 1;

    private array<GameObject@> decals_;
    private uint state_ = 0;

    private array<string> looks_ = {
        "Application/Assets/Decals/Decal_Test.decal",
        "Application/Assets/Decals/Decal_Crack.decal",
        "Application/Assets/Decals/Decal_Cells.decal",
        "Application/Assets/Decals/Decal_Dust.decal"
    };

    void Start()
    {
        Rebuild(count);
    }

    void Rebuild(int newCount)
    {
        for (uint i = 0; i < decals_.length(); ++i) {
            if (decals_[i] !is null) {
                decals_[i].Destroy();
            }
        }
        decals_.resize(0);
        count = newCount;
        state_ = uint(seed) * 2654435761 + 1;
        for (int i = 0; i < count; ++i) {
            Place(i);
        }
        Log("DecalMany: " + count + " 枚を並べました");
    }

    /// 0 以上 1 未満の値
    private float Next()
    {
        state_ = state_ * 1664525 + 1013904223;
        return float(state_ >> 8) / 16777216.0f;
    }

    private float Range(float from, float to)
    {
        return from + (to - from) * Next();
    }

    private void Place(int index)
    {
        const float turn = Range(0.0f, 6.2831853f);
        const float place = Next();
        Vector3 position;
        Vector3 rotation;
        if (place < 0.4f) {
            position = Vector3(Range(-7.0f, 7.0f), Range(0.2f, 4.0f), 6.0f);
            rotation = Vector3(0.0f, 0.0f, turn);
        } else if (place < 0.8f) {
            position = Vector3(Range(-7.0f, 7.0f), 0.0f, Range(-5.5f, 5.8f));
            rotation = Vector3(1.5707963f, turn, 0.0f);
        } else {
            position = Vector3(Range(-6.5f, 6.5f), Range(0.1f, 1.1f), 1.0f);
            rotation = Vector3(0.0f, 0.0f, turn);
        }
        GameObject@ object = owner.InstantiatePrefab("Application/Assets/Prefabs/DecalMark.prefab", "Many_" + index);
        if (object is null) {
            return;
        }
        object.transform.position = position;
        object.transform.rotation = rotation;
        Decal@ decal = object.decal;
        decal.decal = looks_[index % looks_.length()];
        const float size = Range(0.2f, 1.4f);
        decal.size = Vector3(size, size * Range(0.6f, 1.4f), Range(0.1f, 0.6f));
        decal.color = Vector4(Range(0.3f, 1.0f), Range(0.3f, 1.0f), Range(0.3f, 1.0f), 1.0f);
        decal.opacity = Range(0.5f, 1.0f);
        decal.order = int(Range(-2.0f, 3.0f));
        decal.cell = int(Range(0.0f, 4.0f));
        decals_.insertLast(object);
    }
}
