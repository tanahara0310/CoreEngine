using namespace CoreEngine;

// エフェクトの置き場所
const string kHeroEffects = "Application/Assets/Effects/";
// カプセルの中心から地面まで m
const float kHeroFootOffset = 0.92f;
// 早めに押されたボタンを覚えておく時間 s
const float kHeroInputHold = 0.28f;
// 斬り終わってから次の斬りへつながる時間 s
const float kHeroComboHold = 0.4f;

// 技の番号（moves_ の並び）
enum HeroMoveId
{
    HeroMove_None = -1,
    HeroMove_Slash1 = 0,
    HeroMove_Slash2,
    HeroMove_Slash3,
    HeroMove_Fire,
    HeroMove_Thunder,
    HeroMove_Enchant,
    HeroMove_Plunge,
    HeroMove_Dash
}

// 技 1 つの時間割り（秒は技の始めから）
class HeroMove
{
    string clip;
    float duration;
    float cancelAt;    // ここから次の技と移動へ移れる
    float lungeFrom;   // 前へ踏み込む区間
    float lungeTo;
    float lungeSpeed;  // 区間の真ん中での速さ m/s

    HeroMove() {}
    HeroMove(const string&in name, float length, float cancel, float from, float to, float speed)
    {
        clip = name;
        duration = length;
        cancelAt = cancel;
        lungeFrom = from;
        lungeTo = to;
        lungeSpeed = speed;
    }
}

// 少し後に範囲へ当たる攻撃（落雷・火柱）
class HeroBlast
{
    float delay;
    Vector3 position;
    float radius;
    float power;
    bool fire;
}

// 飛んでいる火の玉
class HeroFireball
{
    GameObject@ effect;
    Vector3 velocity;
    float age;
}

// 剣と魔法で戦うプレイヤー。動き・武器・エフェクト・手ごたえ（止め・揺れ・振動）を 1 つの時間割りで合わせる
[DisplayName("剣と魔法：プレイヤー")]
class ActionHero : ScriptComponent
{
    [ObjectRef] [Tooltip("見た目の人型（アニメーター付きの子）")]
    GameObject@ model;

    [ObjectRef] [Tooltip("後ろから追うカメラ")]
    GameObject@ cameraObject;

    [ObjectRef] [Tooltip("刃の中ほど（Weapon_R_Mid へ追従する物）。剣の軌跡と炎を付ける")]
    GameObject@ bladeMiddle;

    [ObjectRef] [Tooltip("左の手のひら（Spell_L へ追従する物）。魔法の構えを付ける")]
    GameObject@ spellHand;

    [ObjectRef] [Tooltip("足元（+Z が前の子）。回避の風と砂を付ける")]
    GameObject@ feet;

    [Range(1.0f, 10.0f)] [Tooltip("走る速さ m/s")]
    float runSpeed = 4.8f;

    [Range(1.0f, 12.0f)] [Tooltip("ダッシュの入力で走る速さ m/s")]
    float sprintSpeed = 6.6f;

    [Range(0.5f, 4.0f)] [Tooltip("スティックを浅く倒したときに歩く速さ m/s")]
    float walkSpeed = 1.5f;

    [Range(5.0f, 80.0f)] [Tooltip("速さが変わるときの加速度 m/s²")]
    float acceleration = 34.0f;

    [Range(2.0f, 30.0f)] [Tooltip("進む向きへ体を回す速さ rad/s")]
    float turnSpeed = 14.0f;

    [Range(4.0f, 20.0f)] [Tooltip("回避で踏み込む速さ m/s")]
    float dashSpeed = 12.0f;

    [Range(1.0f, 60.0f)] [Tooltip("炎の剣が続く時間 s")]
    float enchantSeconds = 20.0f;

    [Range(5.0f, 40.0f)] [Tooltip("火の玉の速さ m/s")]
    float fireballSpeed = 19.0f;

    [Range(0.0f, 2.0f)] [Tooltip("当たったときに止める時間の倍率（0 なら止めない）")]
    float hitStopScale = 1.0f;

    [Range(2.0f, 12.0f)] [Tooltip("カメラの距離 m（ホイールで変えられる）")]
    float cameraDistance = 4.8f;

    [Range(0.0f, 2.0f)] [Tooltip("カメラが見る高さ（カプセルの中心から）m")]
    float lookHeight = 0.55f;

    [Tooltip("カメラが出ない円の中心（高さは使わない）")]
    Vector3 arenaCenter = Vector3(0.0f, 0.0f, 2.0f);

    [Range(0.0f, 100.0f)] [Tooltip("カメラが出ない円の半径 m（0 なら決めない）")]
    float arenaRadius = 16.2f;

    [Range(0.5f, 6.0f)] [Tooltip("矢印キー・右スティックでカメラを回す速さ rad/s")]
    float cameraTurnSpeed = 2.8f;

    [Range(0.0005f, 0.02f)] [Tooltip("右ドラッグでカメラを回す速さ rad/px")]
    float mouseSensitivity = 0.005f;

    private CharacterController@ controller_;
    private Animator@ animator_;
    private array<HeroMove> moves_;
    private array<HeroBlast> blasts_;
    private array<HeroFireball> fireballs_;
    private array<GameObject@> targets_;

    private int move_ = HeroMove_None;
    private float moveTime_ = 0.0f;
    private int queued_ = HeroMove_None;
    private float queuedTime_ = 0.0f;
    private int nextSlash_ = HeroMove_Slash1;
    private float comboTime_ = 0.0f;

    private string clip_ = "Idle";
    private Vector3 velocity_;
    private float yaw_ = 0.0f;
    private float aimYaw_ = 0.0f;
    private Vector3 castPoint_;

    private float enchantTime_ = 0.0f;
    private GameObject@ aura_;

    private float baseTimeScale_ = 1.0f;
    private float hitStop_ = 0.0f;
    private float clock_ = 0.0f;
    private float rumble_ = 0.0f;

    private float cameraYaw_ = 0.0f;
    private float cameraPitch_ = 0.22f;
    private float cameraPull_ = 0.0f;
    private float cameraIdle_ = 10.0f;
    private Vector3 cameraTarget_;

    private int hits_ = 0;
    private float hitsTime_ = 0.0f;
    private UIText@ comboText_;
    private UIText@ stateText_;

    void Start()
    {
        owner.GetComponent(@controller_);
        if (model !is null) {
            @animator_ = model.animator;
        }
        if (controller_ is null || animator_ is null) {
            Warn("ActionHero: CharacterController か model のアニメーターがありません");
        }

        moves_.insertLast(HeroMove("Slash1", 0.60f, 0.32f, 0.08f, 0.26f, 5.0f));
        moves_.insertLast(HeroMove("Slash2", 0.60f, 0.34f, 0.08f, 0.27f, 5.0f));
        moves_.insertLast(HeroMove("Slash3", 0.95f, 0.74f, 0.12f, 0.46f, 6.5f));
        moves_.insertLast(HeroMove("CastFire", 0.62f, 0.40f, 0.08f, 0.22f, 1.2f));
        moves_.insertLast(HeroMove("CastThunder", 1.00f, 0.78f, 0.0f, 0.0f, 0.0f));
        moves_.insertLast(HeroMove("Enchant", 1.15f, 0.92f, 0.0f, 0.0f, 0.0f));
        moves_.insertLast(HeroMove("Plunge", 1.40f, 1.22f, 0.44f, 0.62f, 2.5f));
        moves_.insertLast(HeroMove("Dash", 0.45f, 0.30f, 0.0f, 0.36f, 0.0f));

        targets_ = owner.FindObjectsWithTag("Enemy");

        GameObject@ combo = owner.FindObject("ComboText");
        if (combo !is null) {
            @comboText_ = combo.uiText;
        }
        GameObject@ state = owner.FindObject("StateText");
        if (state !is null) {
            @stateText_ = state.uiText;
        }

        PrepareEffects();

        yaw_ = owner.transform.rotation.y;
        aimYaw_ = yaw_;
        cameraYaw_ = yaw_;
        cameraTarget_ = owner.transform.position;
        PlaceCamera(1.0f);
    }

    void Update()
    {
        const float real = Time::UnscaledDeltaTime() * baseTimeScale_;
        clock_ += real;
        UpdateHitStop(real);
        TurnCamera(real);

        const float dt = Time::DeltaTime();
        if (dt > 0.0f) {
            ReadButtons(dt);
            UpdateMove(dt);
            Walk(dt);
            UpdateClip();
            UpdateBlasts(dt);
            UpdateFireballs(dt);
            UpdateEnchant(dt);
        }
        UpdateTexts(real);
        PlaceCamera(real);
    }

    // 技で出すエフェクトを、続けて重なる数だけ先に用意する
    private void PrepareEffects()
    {
        VisualEffects::Prewarm(kHeroEffects + "Action/SwordTrail.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/SwordTrailHeavy.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Action/SwordTrailFire.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/HitSlash.vfx", 3);
        VisualEffects::Prewarm(kHeroEffects + "Action/HitSlashFire.vfx", 3);
        VisualEffects::Prewarm(kHeroEffects + "Action/GroundSlam.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Action/GroundSlamFire.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/Dash.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/FireballCast.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/Fireball.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/FireballHit.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/ThunderCast.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Showcase/LightningStrike.vfx", 2);
        VisualEffects::Prewarm(kHeroEffects + "Action/EnchantSweep.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Action/EnchantBurst.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Action/SwordAura.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Action/PlungeCharge.vfx");
        VisualEffects::Prewarm(kHeroEffects + "Showcase/FlamePillar.vfx", 3);
    }

    void OnDestroy()
    {
        Time::SetTimeScale(1.0f);
        Input::SetVibration(0.0f, 0.0f);
    }

    // ===== 入力と技の切り替え =====

    private void ReadButtons(float dt)
    {
        if (Input::IsActionTriggered(InputAction::Attack)) { Queue(HeroMove_Slash1); }
        if (Input::IsActionTriggered(InputAction::SkillFireball)) { Queue(HeroMove_Fire); }
        if (Input::IsActionTriggered(InputAction::SkillThunder)) { Queue(HeroMove_Thunder); }
        if (Input::IsActionTriggered(InputAction::SkillEnchant)) { Queue(HeroMove_Enchant); }
        if (Input::IsActionTriggered(InputAction::SkillUltimate)) { Queue(HeroMove_Plunge); }
        if (Input::IsActionTriggered(InputAction::Jump)) { Queue(HeroMove_Dash); }

        comboTime_ -= dt;
        if (comboTime_ <= 0.0f && move_ == HeroMove_None) {
            nextSlash_ = HeroMove_Slash1;
        }

        // 技の途中に押されたボタンは、しばらく覚えておいて次へ移れる時刻に出す
        queuedTime_ -= dt;
        if (queued_ == HeroMove_None) {
            return;
        }
        if (queuedTime_ <= 0.0f) {
            queued_ = HeroMove_None;
            return;
        }
        if (CanStart(queued_)) {
            StartMove(queued_);
            queued_ = HeroMove_None;
        }
    }

    private void Queue(int id)
    {
        queued_ = id;
        queuedTime_ = kHeroInputHold;
    }

    private bool CanStart(int id) const
    {
        if (move_ == HeroMove_None) {
            return true;
        }
        // 斬りと火の玉は、振り終わる前でも回避で止められる
        if (id == HeroMove_Dash && (move_ <= HeroMove_Slash2 || move_ == HeroMove_Fire)) {
            return moveTime_ >= 0.12f;
        }
        return moveTime_ >= moves_[move_].cancelAt;
    }

    private void StartMove(int id)
    {
        if (id <= HeroMove_Slash3) {
            id = nextSlash_;
            nextSlash_ = id == HeroMove_Slash3 ? HeroMove_Slash1 : id + 1;
        } else if (id != HeroMove_Fire) {
            nextSlash_ = HeroMove_Slash1;
        }
        move_ = id;
        moveTime_ = 0.0f;

        Vector3 stick = MoveInput();
        aimYaw_ = Length(stick) > 0.2f ? atan2(stick.x, stick.z) : yaw_;
        if (id == HeroMove_Dash) {
            yaw_ = aimYaw_;
            VisualEffects::PlayAttached(kHeroEffects + "Action/Dash.vfx", feet);
        } else if (id != HeroMove_Enchant) {
            const float reach = id <= HeroMove_Slash3 ? 4.5f : 16.0f;
            GameObject@ target = FindTarget(reach);
            if (target !is null) {
                const Vector3 to = target.transform.position - owner.transform.position;
                aimYaw_ = atan2(to.x, to.z);
            }
        }

        if (animator_ !is null) {
            animator_.speed = 1.0f;
            animator_.SwitchWithBlend(moves_[id].clip, id == HeroMove_Dash ? 0.05f : 0.07f, false);
            clip_ = moves_[id].clip;
        }
        FireMoveEvents(-1.0f, 0.0f);
    }

    // aimYaw_ の前方で、いちばん向きと距離が近い的
    private GameObject@ FindTarget(float reach)
    {
        GameObject@ best = null;
        float bestScore = 1.0e9f;
        const Vector3 from = owner.transform.position;
        for (uint i = 0; i < targets_.length(); ++i) {
            if (targets_[i] is null || !targets_[i].isAlive) {
                continue;
            }
            Vector3 to = targets_[i].transform.position - from;
            to.y = 0.0f;
            const float distance = Length(to);
            const float turn = abs(WrapAngle(atan2(to.x, to.z) - aimYaw_));
            if (distance > reach || turn > 1.3f) {
                continue;
            }
            const float score = distance + turn * 4.0f;
            if (score < bestScore) {
                bestScore = score;
                @best = targets_[i];
            }
        }
        return best;
    }

    // ===== 技 =====

    private void UpdateMove(float dt)
    {
        if (move_ == HeroMove_None) {
            return;
        }
        const float before = moveTime_;
        moveTime_ += dt;
        FireMoveEvents(before, moveTime_);

        const HeroMove@ data = moves_[move_];
        const bool wantsToWalk = moveTime_ >= data.cancelAt && Length(MoveInput()) > 0.2f;
        if (moveTime_ >= data.duration || wantsToWalk) {
            if (move_ <= HeroMove_Slash3) {
                comboTime_ = kHeroComboHold;
            }
            move_ = HeroMove_None;
        }
    }

    // before から now までの間に来た、技の出来事を起こす
    private void FireMoveEvents(float before, float now)
    {
        switch (move_) {
        case HeroMove_Slash1:
            if (Crossed(before, now, 0.10f)) { SwingTrail(false); }
            if (Crossed(before, now, 0.185f)) { SlashHit(Right() * -1.0f - Up(0.25f), 1.0f); }
            break;
        case HeroMove_Slash2:
            if (Crossed(before, now, 0.11f)) { SwingTrail(false); }
            if (Crossed(before, now, 0.20f)) { SlashHit(Right() + Up(0.8f), 1.1f); }
            break;
        case HeroMove_Slash3:
            if (Crossed(before, now, 0.27f)) { SwingTrail(true); }
            if (Crossed(before, now, 0.425f)) { SlamGround(1.15f); }
            break;
        case HeroMove_Fire:
            if (Crossed(before, now, 0.20f)) { ThrowFireball(); }
            break;
        case HeroMove_Thunder:
            if (Crossed(before, now, 0.02f)) { CallThunder(); }
            break;
        case HeroMove_Enchant:
            if (Crossed(before, now, 0.20f)) { VisualEffects::PlayAttached(kHeroEffects + "Action/EnchantSweep.vfx", spellHand); }
            if (Crossed(before, now, 0.62f)) { LightSword(); }
            break;
        case HeroMove_Plunge:
            if (Crossed(before, now, 0.02f)) { VisualEffects::PlayAttached(kHeroEffects + "Action/PlungeCharge.vfx", bladeMiddle); }
            if (Crossed(before, now, 0.10f)) { RaisePillar(0); }
            if (Crossed(before, now, 0.24f)) { RaisePillar(1); }
            if (Crossed(before, now, 0.38f)) { RaisePillar(2); }
            if (Crossed(before, now, 0.60f)) { SlamGround(0.6f); }
            break;
        }
    }

    private void SwingTrail(bool heavy)
    {
        string name = heavy ? "SwordTrailHeavy" : "SwordTrail";
        if (enchantTime_ > 0.0f) {
            name = "SwordTrailFire";
        }
        VisualEffects::PlayAttached(kHeroEffects + "Action/" + name + ".vfx", bladeMiddle);
    }

    // 剣の届く前方の的へ当てる。direction は斬った向き
    private void SlashHit(const Vector3&in direction, float power)
    {
        const bool fire = enchantTime_ > 0.0f;
        const Vector3 cut = Normalize(direction);
        int count = 0;
        for (uint i = 0; i < targets_.length(); ++i) {
            if (targets_[i] is null || !targets_[i].isAlive) {
                continue;
            }
            Vector3 to = targets_[i].transform.position - owner.transform.position;
            to.y = 0.0f;
            const float distance = Length(to);
            if (distance > 2.3f || Dot(to, Forward()) < distance * 0.1f) {
                continue;
            }
            const Vector3 at = owner.transform.position + to * (Max(distance - 0.3f, 0.1f) / Max(distance, 0.1f)) + Up(0.25f);
            VisualEffects::Play(kHeroEffects + (fire ? "Action/HitSlashFire.vfx" : "Action/HitSlash.vfx"), at, LookAngles(cut));
            HitTarget(targets_[i], cut + Forward() * 0.6f, fire ? power * 1.3f : power, fire);
            ++count;
        }
        if (count > 0) {
            StopTime(fire ? 0.085f : 0.06f);
            Rumble(0.12f, 0.5f);
        }
    }

    // 剣の先の地面を打つ
    private void SlamGround(float ahead)
    {
        const bool fire = enchantTime_ > 0.0f || move_ == HeroMove_Plunge;
        Vector3 at = owner.transform.position + Forward() * ahead;
        at.y = FloorHeight();
        VisualEffects::Play(kHeroEffects + (fire ? "Action/GroundSlamFire.vfx" : "Action/GroundSlam.vfx"), at);
        HitArea(at, 2.6f, 2.0f, fire);
        StopTime(0.09f);
        Rumble(0.25f, 1.0f);
    }

    private void ThrowFireball()
    {
        const Vector3 at = spellHand !is null ? spellHand.transform.worldPosition : owner.transform.position + Forward() * 0.6f;
        const Vector3 muzzle = at + Forward() * 0.18f;
        VisualEffects::Play(kHeroEffects + "Action/FireballCast.vfx", muzzle, Vector3(0.0f, yaw_, 0.0f));

        HeroFireball ball;
        @ball.effect = VisualEffects::Play(kHeroEffects + "Action/Fireball.vfx", muzzle);
        ball.velocity = Forward() * fireballSpeed;
        ball.age = 0.0f;
        fireballs_.insertLast(ball);
        Rumble(0.1f, 0.4f);
    }

    private void CallThunder()
    {
        VisualEffects::PlayAttached(kHeroEffects + "Action/ThunderCast.vfx", spellHand);
        GameObject@ target = FindTarget(16.0f);
        castPoint_ = target !is null ? target.transform.position : owner.transform.position + Forward() * 6.0f;
        castPoint_.y = FloorHeight();
        VisualEffects::Play(kHeroEffects + "Showcase/LightningStrike.vfx", castPoint_);
        AddBlast(0.70f, castPoint_, 2.4f, 2.2f, false);
    }

    private void LightSword()
    {
        enchantTime_ = enchantSeconds;
        VisualEffects::PlayAttached(kHeroEffects + "Action/EnchantBurst.vfx", bladeMiddle);
        if (aura_ is null) {
            @aura_ = VisualEffects::PlayAttached(kHeroEffects + "Action/SwordAura.vfx", bladeMiddle);
        }
        Rumble(0.2f, 0.5f);
    }

    // 前方へ続く火柱の index 本目
    private void RaisePillar(int index)
    {
        const float side = index == 1 ? 0.7f : (index == 2 ? -0.7f : 0.0f);
        Vector3 at = owner.transform.position + Forward() * (3.0f + 2.4f * float(index)) + Right() * side;
        at.y = FloorHeight();
        VisualEffects::Play(kHeroEffects + "Showcase/FlamePillar.vfx", at);
        AddBlast(0.80f, at, 2.2f, 2.6f, true);
    }

    private void UpdateEnchant(float dt)
    {
        if (enchantTime_ <= 0.0f) {
            return;
        }
        enchantTime_ -= dt;
        if (aura_ is null) {
            return;
        }
        VisualEffect@ effect = aura_.visualEffect;
        if (enchantTime_ <= 0.0f) {
            effect.Stop();
            effect.intensity = 1.0f;
            @aura_ = null;
        } else {
            effect.intensity = Clamp(enchantTime_ / 2.0f, 0.25f, 1.0f);
        }
    }

    // ===== 飛び道具と範囲 =====

    private void AddBlast(float delay, const Vector3&in position, float radius, float power, bool fire)
    {
        HeroBlast blast;
        blast.delay = delay;
        blast.position = position;
        blast.radius = radius;
        blast.power = power;
        blast.fire = fire;
        blasts_.insertLast(blast);
    }

    private void UpdateBlasts(float dt)
    {
        for (int i = int(blasts_.length()) - 1; i >= 0; --i) {
            blasts_[i].delay -= dt;
            if (blasts_[i].delay > 0.0f) {
                continue;
            }
            const HeroBlast blast = blasts_[i];
            blasts_.removeAt(i);
            if (HitArea(blast.position, blast.radius, blast.power, blast.fire) > 0) {
                StopTime(0.05f);
            }
            Rumble(0.3f, 1.0f);
        }
    }

    private void UpdateFireballs(float dt)
    {
        for (int i = int(fireballs_.length()) - 1; i >= 0; --i) {
            HeroFireball@ ball = fireballs_[i];
            ball.age += dt;
            Vector3 position = ball.effect.transform.position;
            const Vector3 before = position;
            position = position + ball.velocity * dt;

            bool burst = ball.age > 1.6f || position.y < FloorHeight() + 0.15f;
            for (uint k = 0; k < targets_.length() && !burst; ++k) {
                if (targets_[k] is null || !targets_[k].isAlive) {
                    continue;
                }
                Vector3 nearest = ClosestOnSegment(before, position, targets_[k].transform.position);
                const Vector3 gap = targets_[k].transform.position - nearest;
                if (Length(Vector3(gap.x, 0.0f, gap.z)) < 0.55f && abs(gap.y) < 1.2f) {
                    position = nearest;
                    burst = true;
                }
            }
            ball.effect.transform.position = position;
            if (!burst) {
                continue;
            }
            ball.effect.visualEffect.Stop();
            VisualEffects::Play(kHeroEffects + "Action/FireballHit.vfx", position);
            if (HitArea(position, 2.2f, 1.8f, true) > 0) {
                StopTime(0.05f);
            }
            Rumble(0.2f, 0.8f);
            fireballs_.removeAt(i);
        }
    }

    // 範囲の的へ、中心から外へ向かって当てる
    private int HitArea(const Vector3&in center, float radius, float power, bool fire)
    {
        int count = 0;
        for (uint i = 0; i < targets_.length(); ++i) {
            if (targets_[i] is null || !targets_[i].isAlive) {
                continue;
            }
            Vector3 away = targets_[i].transform.position - center;
            away.y = 0.0f;
            const float distance = Length(away);
            if (distance > radius) {
                continue;
            }
            const Vector3 direction = distance > 0.2f ? away * (1.0f / distance) : Forward();
            HitTarget(targets_[i], direction, power * (1.0f - 0.5f * distance / radius), fire);
            ++count;
        }
        return count;
    }

    private void HitTarget(GameObject@ target, const Vector3&in direction, float power, bool fire)
    {
        TrainingDummy@ dummy;
        if (target.GetComponent(@dummy) && dummy !is null) {
            dummy.Hit(direction, power, fire);
        }
        ++hits_;
        hitsTime_ = 2.0f;
    }

    // ===== 移動 =====

    // カメラから見た移動の入力（長さ 0〜1）
    private Vector3 MoveInput() const
    {
        const Vector2 axis = Input::GetAxis2D(InputAction::MoveLeft, InputAction::MoveRight,
            InputAction::MoveBack, InputAction::MoveForward);
        Vector3 direction = Vector3(cos(cameraYaw_), 0.0f, -sin(cameraYaw_)) * axis.x
            + Vector3(sin(cameraYaw_), 0.0f, cos(cameraYaw_)) * axis.y;
        const float amount = Length(direction);
        return amount > 1.0f ? direction * (1.0f / amount) : direction;
    }

    private void Walk(float dt)
    {
        Vector3 wanted;
        if (move_ == HeroMove_None) {
            const Vector3 stick = MoveInput();
            const float amount = Length(stick);
            if (amount > 0.2f) {
                float speed = amount < 0.65f ? walkSpeed : runSpeed;
                if (Input::IsActionPressed(InputAction::Sprint)) {
                    speed = sprintSpeed;
                }
                wanted = stick * (speed / amount);
                yaw_ = TurnToward(yaw_, atan2(stick.x, stick.z), turnSpeed * dt);
            }
            const Vector3 change = wanted - velocity_;
            const float step = acceleration * dt;
            const float gap = Length(change);
            velocity_ = gap > step ? velocity_ + change * (step / gap) : wanted;
        } else {
            yaw_ = TurnToward(yaw_, aimYaw_, (moveTime_ < 0.2f ? 22.0f : 3.0f) * dt);
            const HeroMove@ data = moves_[move_];
            float speed = 0.0f;
            if (move_ == HeroMove_Dash) {
                speed = dashSpeed * (1.0f - Ease(EaseType::EaseInQuad, Saturate(moveTime_ / data.lungeTo)));
            } else if (moveTime_ > data.lungeFrom && moveTime_ < data.lungeTo) {
                const float s = (moveTime_ - data.lungeFrom) / (data.lungeTo - data.lungeFrom);
                speed = data.lungeSpeed * sin(s * 3.14159265f);
            }
            velocity_ = Forward() * speed;
        }
        if (controller_ !is null) {
            controller_.SimpleMove(velocity_);
        }
        owner.transform.rotation = Vector3(0.0f, yaw_, 0.0f);
    }

    private void UpdateClip()
    {
        if (animator_ is null || move_ != HeroMove_None) {
            return;
        }
        const float speed = Length(velocity_);
        string next = "Idle";
        if (speed > 2.6f) {
            next = "Run";
        } else if (speed > 0.3f) {
            next = "Walk";
        }
        if (next != clip_ && animator_.SwitchWithBlend(next, 0.14f, true)) {
            clip_ = next;
        }
        // Run は 3.5 m/s、Walk は 1.4 m/s の歩幅で作ってある
        if (clip_ == "Run") {
            animator_.speed = Clamp(speed / 3.5f, 0.9f, 1.6f);
        } else if (clip_ == "Walk") {
            animator_.speed = Clamp(speed / 1.4f, 0.8f, 1.5f);
        } else {
            animator_.speed = 1.0f;
        }
    }

    // ===== 手ごたえ =====

    // 当たった瞬間に、ごく短く時間を止める
    private void StopTime(float seconds)
    {
        hitStop_ = Max(hitStop_, seconds * hitStopScale);
    }

    private void UpdateHitStop(float real)
    {
        hitStop_ = Max(hitStop_ - real, 0.0f);
        Time::SetTimeScale(baseTimeScale_ * (hitStop_ > 0.0f ? 0.04f : 1.0f));
        if (rumble_ > 0.0f) {
            rumble_ -= real;
            if (rumble_ <= 0.0f) {
                Input::SetVibration(0.0f, 0.0f);
            }
        }
    }

    private void Rumble(float seconds, float power)
    {
        rumble_ = Max(rumble_, seconds);
        Input::SetVibration(power, power * 0.7f);
    }

    private void UpdateTexts(float real)
    {
        hitsTime_ -= real;
        if (hitsTime_ <= 0.0f) {
            hits_ = 0;
        }
        if (comboText_ !is null) {
            comboText_.text = hits_ > 0 ? formatInt(hits_) + " HIT" : "";
        }
        if (stateText_ !is null) {
            stateText_.text = enchantTime_ > 0.0f ? "炎の剣  " + formatInt(int(ceil(enchantTime_))) + " 秒" : "";
        }
    }

    // ===== カメラ =====

    private void TurnCamera(float dt)
    {
        const Vector2 look = Input::GetAxis2D(InputAction::LookLeft, InputAction::LookRight,
            InputAction::LookDown, InputAction::LookUp);
        cameraYaw_ += look.x * cameraTurnSpeed * dt;
        cameraPitch_ -= look.y * cameraTurnSpeed * 0.6f * dt;
        cameraIdle_ += dt;
        if (abs(look.x) + abs(look.y) > 0.05f) {
            cameraIdle_ = 0.0f;
        }

        if (Input::IsPointerOverGame()) {
            if (Input::IsMouseButtonPressed(MouseButton::Right)) {
                const Vector2 delta = Input::GetMouseDelta();
                cameraYaw_ += delta.x * mouseSensitivity;
                cameraPitch_ += delta.y * mouseSensitivity;
                cameraIdle_ = 0.0f;
            }
            cameraDistance = Clamp(cameraDistance - Input::GetWheelDelta() * 0.5f, 2.0f, 12.0f);
        }

        // カメラに触っていないあいだは、横へ走る分だけ進む向きへゆっくり回り込む
        if (cameraIdle_ > 0.8f && move_ == HeroMove_None) {
            const Vector3 side = Vector3(cos(cameraYaw_), 0.0f, -sin(cameraYaw_));
            cameraYaw_ += Clamp(Dot(velocity_, side) / runSpeed, -1.0f, 1.0f) * 0.9f * dt;
        }
        cameraPitch_ = Clamp(cameraPitch_, -0.2f, 1.2f);
    }

    private void PlaceCamera(float dt)
    {
        if (cameraObject is null) {
            return;
        }
        // 大技と落雷は引いて見せる
        const bool wide = move_ == HeroMove_Plunge || move_ == HeroMove_Thunder || blasts_.length() > 0;
        cameraPull_ = Lerp(cameraPull_, wide ? 2.6f : 0.0f, 1.0f - exp(-4.0f * dt));
        cameraTarget_ = Lerp(cameraTarget_, owner.transform.position, 1.0f - exp(-16.0f * dt));

        const Vector3 target = cameraTarget_ + Up(lookHeight + cameraPull_ * 0.12f);
        const float flat = cos(cameraPitch_);
        Vector3 eye = target - Vector3(sin(cameraYaw_) * flat, -sin(cameraPitch_), cos(cameraYaw_) * flat)
            * (cameraDistance + cameraPull_);
        eye = target + (eye - target) * InsideArena(target, eye);
        eye.y = Max(eye.y, FloorHeight() + 0.35f);
        cameraObject.transform.position = eye;
        cameraObject.transform.rotation = LookAngles(target - eye);
    }

    // target から eye への線が円の縁へ届くまでの割合（円の中に収まるなら 1）
    private float InsideArena(const Vector3&in target, const Vector3&in eye) const
    {
        const Vector2 from = Vector2(target.x - arenaCenter.x, target.z - arenaCenter.z);
        const Vector2 along = Vector2(eye.x - target.x, eye.z - target.z);
        const float a = LengthSquared(along);
        const float c = LengthSquared(from) - arenaRadius * arenaRadius;
        if (arenaRadius <= 0.0f || a < 1.0e-4f || c >= 0.0f) {
            return 1.0f;
        }
        const float b = Dot(from, along);
        return Min((-b + sqrt(b * b - a * c)) / a, 1.0f);
    }

    // ===== 計算 =====

    private Vector3 Forward() const { return Vector3(sin(yaw_), 0.0f, cos(yaw_)); }
    private Vector3 Right() const { return Vector3(cos(yaw_), 0.0f, -sin(yaw_)); }
    private Vector3 Up(float amount) const { return Vector3(0.0f, amount, 0.0f); }
    private float FloorHeight() const { return owner.transform.position.y - kHeroFootOffset; }
    private bool Crossed(float before, float now, float at) const { return before < at && now >= at; }

    // +Z を direction へ向ける回転
    private Vector3 LookAngles(const Vector3&in direction) const
    {
        return Vector3(atan2(-direction.y, Length(Vector3(direction.x, 0.0f, direction.z))), atan2(direction.x, direction.z), 0.0f);
    }

    private float WrapAngle(float angle) const
    {
        return atan2(sin(angle), cos(angle));
    }

    private float TurnToward(float angle, float target, float amount) const
    {
        return angle + Clamp(WrapAngle(target - angle), -amount, amount);
    }

    private Vector3 ClosestOnSegment(const Vector3&in a, const Vector3&in b, const Vector3&in point) const
    {
        const Vector3 along = b - a;
        const float t = Saturate(Dot(point - a, along) / Max(LengthSquared(along), 1.0e-6f));
        return a + along * t;
    }

    // ===== 命令の口（script.call）から呼ぶもの =====

    // 時間の速さの基準を変える（1 で通常）
    void SetSpeed(float scale)
    {
        baseTimeScale_ = scale;
    }

    // 見えている時間 [s]（当たりの止めも含む）
    float Clock()
    {
        return clock_;
    }

    // 位置・向き・カメラの向きを決めて構えへ戻す
    void Place(float x, float z, float yawDegrees, float cameraYawDegrees)
    {
        owner.transform.position = Vector3(x, kHeroFootOffset, z);
        yaw_ = yawDegrees * 3.14159265f / 180.0f;
        aimYaw_ = yaw_;
        cameraYaw_ = cameraYawDegrees * 3.14159265f / 180.0f;
        velocity_ = Vector3(0.0f, 0.0f, 0.0f);
        move_ = HeroMove_None;
        cameraTarget_ = owner.transform.position;
    }

    // カメラの距離と見下ろす角度（度）を決める
    void SetCamera(float distance, float pitchDegrees)
    {
        cameraDistance = distance;
        cameraPitch_ = pitchDegrees * 3.14159265f / 180.0f;
    }

    // 今の動き・技の経過・位置・続けて当てた数を 1 行にする
    string Status()
    {
        const Vector3 p = owner.transform.position;
        return "clip=" + clip_ + " move=" + formatInt(move_) + " t=" + formatFloat(moveTime_, "", 0, 2)
            + " pos=" + formatFloat(p.x, "", 0, 2) + "," + formatFloat(p.y, "", 0, 2) + "," + formatFloat(p.z, "", 0, 2)
            + " yaw=" + formatFloat(yaw_, "", 0, 2) + " hits=" + formatInt(hits_);
    }
}
