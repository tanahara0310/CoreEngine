using namespace CoreEngine;

// カメラの forward の試験：毎フレーム Marker を camera.position + camera.forward * distance へ置く。
// 再生して 60 フレーム目に、forward がカメラの見ている向きかを Test::Check で確かめて Test::Done を出す
[DisplayName("試験：カメラの forward")]
class CameraForwardProbe : ScriptComponent
{
    [Range(1.0f, 20.0f)] [Tooltip("Marker を置く、カメラからの距離（m）")]
    float distance = 5.0f;

    private GameObject@ marker_;
    private GameObject@ cameraObject_;
    private UIText@ status_;
    private int frame_ = 0;

    void Start()
    {
        @marker_ = owner.FindObject("Marker");
        @cameraObject_ = owner.FindObject("MainCamera");
        @status_ = owner.FindObject("Status").uiText;
    }

    void Update()
    {
        ++frame_;
        GameCamera@ camera = Scene::GetGameCamera();
        const Vector3 forward = camera.forward;
        const Vector3 ahead = camera.position + forward * distance;
        if (marker_ !is null) {
            marker_.transform.position = ahead;
        }

        const Vector3 expected = ExpectedForward();
        const Vector3 screen = camera.WorldToScreenPoint(ahead);
        if (status_ !is null) {
            status_.text = "camera.forward " + Format(forward)
                + "\n回転から求めた向き " + Format(expected)
                + "\nforward の先の点の画面の位置 " + Format(screen);
        }

        if (frame_ == 60) {
            Test::Check(abs(Length(forward) - 1.0f) < 0.001f, "forward の長さが 1");
            Test::Check(Dot(forward, expected) > 0.999f, "forward が MainCamera の回転で +Z を回した向きと合う");
            Test::Check(screen.z > 0.0f, "forward の先の点がカメラの前にある");
            Test::Check(abs(screen.x - 960.0f) < 2.0f && abs(screen.y - 540.0f) < 2.0f,
                        "forward の先の点が画面の真ん中に写る");

            Vector3 origin;
            Vector3 direction;
            camera.ScreenPointToRay(Vector2(960.0f, 540.0f), origin, direction);
            Test::Check(Dot(direction, forward) > 0.999f, "画面の真ん中を通るレイの向きと合う");
            Test::Done();
        }
    }

    // MainCamera の回転（x が上下・y が左右）で +Z を回した向き
    private Vector3 ExpectedForward()
    {
        if (cameraObject_ is null) {
            return Vector3(0.0f, 0.0f, 1.0f);
        }
        const Vector3 rotation = cameraObject_.transform.rotation;
        return Vector3(sin(rotation.y) * cos(rotation.x), -sin(rotation.x), cos(rotation.y) * cos(rotation.x));
    }

    private string Format(const Vector3 &in value)
    {
        return "(" + formatFloat(value.x, "", 0, 3) + ", " + formatFloat(value.y, "", 0, 3) + ", "
            + formatFloat(value.z, "", 0, 3) + ")";
    }
}
