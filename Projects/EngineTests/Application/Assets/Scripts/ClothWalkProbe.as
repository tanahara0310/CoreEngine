using namespace CoreEngine;

// 置いた所から手前（-Z）へ distance m 歩いて戻るのを繰り返し、のれんをくぐる
[DisplayName("試験：のれんをくぐって往復する")]
class ClothWalkProbe : ScriptComponent
{
    [Tooltip("歩く速さ [m/s]")]
    float speed = 1.6f;

    [Tooltip("片道の長さ [m]")]
    float distance = 3.4f;

    private CharacterController@ controller_;
    private Vector3 start_;
    private float direction_ = -1.0f;

    void Start()
    {
        @controller_ = owner.characterController;
        start_ = owner.transform.position;
    }

    void Update()
    {
        if (controller_ is null) {
            return;
        }
        const float walked = start_.z - owner.transform.position.z;
        if (direction_ < 0.0f && walked >= distance) {
            direction_ = 1.0f;
        } else if (direction_ > 0.0f && walked <= 0.0f) {
            direction_ = -1.0f;
        }
        const Vector3 rotation = owner.transform.rotation;
        owner.transform.rotation = Vector3(rotation.x, direction_ < 0.0f ? 3.14159265f : 0.0f, rotation.z);
        controller_.SimpleMove(Vector3(0.0f, 0.0f, direction_ * speed));
        if (owner.animator !is null) {
            owner.animator.SetFloat("Speed", speed);
            owner.animator.SetBool("Grounded", controller_.grounded);
        }
    }
}
