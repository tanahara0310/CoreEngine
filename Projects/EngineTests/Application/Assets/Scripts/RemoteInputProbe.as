using namespace CoreEngine;

// 命令の口の入力の試験：MoveRight・Jump・Space キーの押した／離したと量を Console に出す。
// Interact でボタンを選んで UI の場面にし、UICancel で選択を外す。Mover は MoveRight の量で右へ動く
[DisplayName("試験：命令の口の入力")]
class RemoteInputProbe : ScriptComponent
{
    [Tooltip("MoveRight の量が 1 のときに 1 秒で動く距離")]
    float speed = 2.0f;

    private GameObject@ mover_;
    private UIButton@ button_;
    private UIText@ status_;
    private int frame_ = 0;
    private int moveTriggerFrame_ = 0;
    private int moveTriggers_ = 0;
    private int moveReleases_ = 0;
    private bool focused_ = false;

    void Start()
    {
        @mover_ = owner.FindObject("Mover");
        @button_ = owner.FindObject("MenuButton").uiButton;
        @status_ = owner.FindObject("Status").uiText;
        Log("RemoteInputProbe: 始めました");
    }

    void Update()
    {
        ++frame_;
        const float axis = Input::GetAxisValue(InputAction::MoveRight);

        if (Input::IsActionTriggered(InputAction::MoveRight)) {
            ++moveTriggers_;
            moveTriggerFrame_ = frame_;
            Log("RemoteInputProbe: MoveRight を押した 量=" + formatFloat(axis, "", 0, 2)
                + " プレイヤー0=" + Bool(Input::IsActionPressed(InputAction::MoveRight, 0)));
        }
        if (Input::IsActionReleased(InputAction::MoveRight)) {
            ++moveReleases_;
            Log("RemoteInputProbe: MoveRight を離した 押していたフレーム=" + (frame_ - moveTriggerFrame_));
        }
        if (Input::IsActionTriggered(InputAction::Jump)) {
            Log("RemoteInputProbe: Jump を押した Space=" + Bool(Input::IsKeyPressed(Key::Space)));
        }
        if (Input::IsKeyReleased(Key::Space)) {
            Log("RemoteInputProbe: Space を離した");
        }

        if (Input::IsActionTriggered(InputAction::Interact)) {
            button_.Focus();
        }
        if (UI::HasFocus() && Input::IsActionTriggered(InputAction::UICancel)) {
            UI::ClearFocus();
        }
        const bool focused = UI::HasFocus();
        if (focused != focused_) {
            focused_ = focused;
            Log(focused ? "RemoteInputProbe: ボタンを選んだ（UI の場面）" : "RemoteInputProbe: 選択を外した（Game の場面）");
        }

        if (mover_ !is null) {
            Vector3 position = mover_.transform.position;
            position.x += axis * speed * Time::DeltaTime();
            mover_.transform.position = position;
        }
        UpdateStatus(axis);
    }

    private string Bool(bool value)
    {
        return value ? "true" : "false";
    }

    private void UpdateStatus(float axis)
    {
        if (status_ is null) {
            return;
        }
        string text = "MoveRight: " + (Input::IsActionPressed(InputAction::MoveRight) ? "押している" : "離している")
            + "  量 " + formatFloat(axis, "", 0, 2) + "\n";
        text += "押した回数 " + moveTriggers_ + "  離した回数 " + moveReleases_ + "\n";
        text += "Space: " + (Input::IsKeyPressed(Key::Space) ? "押している" : "離している") + "\n";
        text += "場面: " + (focused_ ? "UI（ボタンを選んでいる）" : "Game");
        status_.text = text;
    }
}
