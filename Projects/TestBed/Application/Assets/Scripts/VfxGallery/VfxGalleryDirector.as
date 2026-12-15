using namespace CoreEngine;

// 1 か所でエフェクトを切り替えて見せる。A・D で前後、Space で流し直し、E で自動の順送り
[DisplayName("パターン集：エフェクトを切り替えて見せる")]
class VfxGalleryDirector : ScriptComponent
{
    [Tooltip("順に自動で切り替える")]
    bool tour = true;

    [Tooltip("カメラが次の構図へ寄る速さ")]
    float cameraSpeed = 5.0f;

    private array<string> files_;
    private array<string> titles_;
    private array<string> notes_;
    private array<Vector3> eyes_;
    private array<Vector3> angles_;
    private array<float> spans_;
    private array<string> props_;
    private VisualEffect@ stage_;
    private GameObject@ camera_;
    private GameObject@ hero_;
    private GameObject@ target_;
    private UIText@ title_;
    private UIText@ note_;
    private UIText@ help_;
    private int index_ = 0;
    private float timer_ = 0.0f;
    private float elapsed_ = 0.0f;

    // ファイルの名前・題・使っている物・目の位置・カメラの向き・流し直すまでの秒・添える物
    void AddShot(const string&in file, const string&in title, const string&in note, const Vector3&in eye, const Vector3&in angle,
                 float span, const string&in prop)
    {
        files_.insertLast("Application/Assets/Effects/Gallery/" + file + ".vfx");
        titles_.insertLast(title);
        notes_.insertLast(note);
        eyes_.insertLast(eye);
        angles_.insertLast(angle);
        spans_.insertLast(span);
        props_.insertLast(prop);
    }

    UIText@ FindText(const string&in name)
    {
        GameObject@ found = owner.FindObject(name);
        return found is null ? null : found.uiText;
    }

    void Start()
    {
        AddShot("IceBurst", "氷結", "氷の結晶の絵 4 枚 ＋ 後ろの景色を曲げて見せる材質 ＋ 霜の枝の絵",
                Vector3(0.00f, 2.10f, -6.60f), Vector3(0.09f, 0.00f, 0.00f), 4.0f, "");
        AddShot("WaterPillar", "水柱", "筒を流れる水は式だけで計算（絵なし） ＋ しぶきの連番 16 コマ ＋ 床で跳ねるしずく",
                Vector3(0.00f, 2.40f, -8.00f), Vector3(-0.02f, 0.00f, 0.00f), 4.2f, "");
        AddShot("Tornado", "竜巻", "筒を回る風も式だけで計算 ＋ 煙の連番 ＋ 木の葉の絵 4 枚 ＋ らせんの帯",
                Vector3(0.00f, 2.50f, -8.60f), Vector3(-0.03f, 0.00f, 0.00f), 5.9f, "");
        AddShot("BlackHole", "ブラックホール", "円盤・黒い穴・縁の光は式だけで計算 ＋ 後ろの景色を吸い込むゆがみ",
                Vector3(0.00f, 2.90f, -7.80f), Vector3(0.05f, 0.00f, 0.00f), 6.0f, "");
        AddShot("Meteor", "隕石", "炎と煙の連番 ＋ 床に当たった粒が次の爆発を出す「出来事」",
                Vector3(0.40f, 2.30f, -11.50f), Vector3(-0.07f, 0.00f, 0.00f), 5.0f, "");
        AddShot("Beam", "収束ビーム", "ビームは式だけで計算 ＋ 巻きつく帯 ＋ 電撃の絵",
                Vector3(0.00f, 2.10f, -8.00f), Vector3(0.09f, 0.00f, 0.00f), 4.6f, "BeamTarget");
        AddShot("Heal", "回復", "月桂樹の陣と十字の絵 ＋ 立ち昇る光の幕は式",
                Vector3(0.00f, 1.80f, -5.00f), Vector3(0.10f, 0.00f, 0.00f), 3.9f, "Hero");
        AddShot("HexShield", "六角の盾", "1 枚の平らな板に、球に貼った六角形を式で描く（絵なし）",
                Vector3(0.00f, 1.60f, -5.80f), Vector3(0.05f, 0.00f, 0.00f), 5.2f, "Hero");
        AddShot("Portal", "転移の門", "門の中の空・星・縁の火は式だけで計算 ＋ 火花 ＋ 回る火の帯",
                Vector3(0.90f, 1.90f, -6.60f), Vector3(0.00f, -0.12f, 0.00f), 6.0f, "");
        AddShot("Sakura", "桜吹雪", "花びらの絵 4 枚を 3 つの軸で回す ＋ 桜の紋の絵",
                Vector3(0.00f, 2.00f, -6.40f), Vector3(0.05f, 0.00f, 0.00f), 6.0f, "Hero");
        AddShot("Fireworks", "花火", "光の点の絵だけで作る。消えた粒が次の火花を出す「出来事」を 2 段つなぐ",
                Vector3(0.00f, 1.70f, -10.50f), Vector3(-0.42f, 0.00f, 0.00f), 6.6f, "");
        AddShot("ToonBlast", "アニメ調の爆発", "輪郭と 4 段の色で塗った連番 16 コマ ＋ 集中線",
                Vector3(0.00f, 1.90f, -8.60f), Vector3(0.04f, 0.00f, 0.00f), 2.8f, "");
        GameObject@ stage = owner.FindObject("Stage");
        if (stage !is null) {
            @stage_ = stage.visualEffect;
        }
        @camera_ = owner.FindObject("MainCamera");
        @hero_ = owner.FindObject("Hero");
        @target_ = owner.FindObject("BeamTarget");
        @title_ = FindText("TitleText");
        @note_ = FindText("NoteText");
        @help_ = FindText("HelpText");
        if (hero_ !is null && hero_.animator !is null) {
            hero_.animator.Play("Idle");
        }
        for (uint i = 0; i < files_.length(); ++i) {
            VisualEffects::Prewarm(files_[i]);
        }
        Select(0, true);
    }

    // 指定のエフェクトを頭から流し、そこに留まる
    void Show(int index)
    {
        tour = false;
        Select(index, true);
    }

    // 最初のエフェクトから順に見せ直す
    void Restart()
    {
        tour = true;
        elapsed_ = 0.0f;
        Select(0, true);
    }

    // 時間の速さを変える（1 で通常・小さくするとスローで見られる）
    void SetSpeed(float scale)
    {
        Time::SetTimeScale(scale);
    }

    // 始めてからの時間 [s]（時間の速さを掛けた時間）
    float Elapsed()
    {
        return elapsed_;
    }

    // 画面の文字を出すか
    void ShowTexts(bool show)
    {
        if (title_ !is null) { title_.gameObject.active = show; }
        if (note_ !is null) { note_.gameObject.active = show; }
        if (help_ !is null) { help_.gameObject.active = show; }
    }

    // 別のエフェクトのファイルを今の構図で流す
    void PlayFile(const string&in path)
    {
        tour = false;
        timer_ = 0.0f;
        if (stage_ !is null) {
            stage_.SetEffect(path);
            stage_.Restart();
        }
    }

    void Select(int index, bool cut)
    {
        const int count = int(files_.length());
        index_ = (index % count + count) % count;
        if (title_ !is null) {
            title_.text = "" + (index_ + 1) + " / " + count + "　" + titles_[index_];
        }
        if (note_ !is null) {
            note_.text = notes_[index_];
        }
        if (hero_ !is null) {
            hero_.active = props_[index_] == "Hero";
        }
        if (target_ !is null) {
            target_.active = props_[index_] == "BeamTarget";
        }
        if (cut && camera_ !is null) {
            camera_.transform.position = eyes_[index_];
            camera_.transform.rotation = angles_[index_];
        }
        Replay();
    }

    void Replay()
    {
        timer_ = 0.0f;
        if (stage_ !is null) {
            stage_.SetEffect(files_[index_]);
            stage_.Restart();
        }
    }

    void Update()
    {
        const float dt = Time::DeltaTime();
        elapsed_ += dt;
        timer_ += dt;
        if (Input::IsActionTriggered(InputAction::MoveLeft)) {
            tour = false;
            Select(index_ - 1, false);
        }
        if (Input::IsActionTriggered(InputAction::MoveRight)) {
            tour = false;
            Select(index_ + 1, false);
        }
        if (Input::IsActionTriggered(InputAction::Jump)) {
            Replay();
        }
        if (Input::IsActionTriggered(InputAction::Interact)) {
            tour = !tour;
        }
        if (timer_ >= spans_[index_]) {
            if (tour) {
                Select(index_ + 1, false);
            } else {
                Replay();
            }
        }
        if (camera_ !is null) {
            const float t = Clamp(cameraSpeed * dt, 0.0f, 1.0f);
            Vector3 position = camera_.transform.position;
            Vector3 rotation = camera_.transform.rotation;
            camera_.transform.position = position + (eyes_[index_] - position) * t;
            camera_.transform.rotation = rotation + (angles_[index_] - rotation) * t;
        }
    }
}
