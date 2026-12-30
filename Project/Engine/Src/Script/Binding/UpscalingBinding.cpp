#include "pch.h"
#include "Script/Binding/UpscalingBinding.h"

#include "Graphics/Upscaling/Upscaling.h"
#include "Script/Binding/BindingRegistrar.h"
#include "Script/ScriptCVarWrites.h"

#include <angelscript.h>

namespace CoreEngine::Script
{
    namespace
    {
        /// @brief 停止したら元へ戻るように控えてから書く
        template <class T>
        void Write(CVar<T>& cvar, const T& value)
        {
            CVarWrites::RememberOriginal(cvar);
            cvar.Set(value);
        }

        void SetMethod(UpscaleMethod method) { Write(UpscaleCVars::Method, static_cast<int>(method)); }
        UpscaleMethod GetMethod() { return static_cast<UpscaleMethod>(UpscaleCVars::Method.Get()); }
        void SetQuality(UpscaleQuality quality) { Write(UpscaleCVars::Quality, static_cast<int>(quality)); }
        UpscaleQuality GetQuality() { return static_cast<UpscaleQuality>(UpscaleCVars::Quality.Get()); }
        void SetSharpness(float sharpness) { Write(UpscaleCVars::Sharpness, sharpness); }
        float GetSharpness() { return UpscaleCVars::Sharpness.Get(); }
        void SetRayReconstruction(bool isEnabled) { Write(UpscaleCVars::RayReconstruction, isEnabled); }
        bool GetRayReconstruction() { return UpscaleCVars::RayReconstruction.Get(); }
    }

    bool RegisterUpscalingBinding(asIScriptEngine* engine)
    {
        if (!engine) {
            return false;
        }

        BindingRegistrar r(engine);
        r.Enum("UpscaleMethod");
        r.EnumValue("UpscaleMethod", "Off", static_cast<int>(UpscaleMethod::Off));
        r.EnumValue("UpscaleMethod", "Auto", static_cast<int>(UpscaleMethod::Auto));
        r.EnumValue("UpscaleMethod", "DLSS", static_cast<int>(UpscaleMethod::DLSS));
        r.EnumValue("UpscaleMethod", "FSR", static_cast<int>(UpscaleMethod::FSR));
        r.EnumValue("UpscaleMethod", "Stretch", static_cast<int>(UpscaleMethod::Stretch));
        r.Enum("UpscaleQuality");
        r.EnumValue("UpscaleQuality", "Native", static_cast<int>(UpscaleQuality::Native));
        r.EnumValue("UpscaleQuality", "Quality", static_cast<int>(UpscaleQuality::Quality));
        r.EnumValue("UpscaleQuality", "Balanced", static_cast<int>(UpscaleQuality::Balanced));
        r.EnumValue("UpscaleQuality", "Performance", static_cast<int>(UpscaleQuality::Performance));

        r.Namespace("Upscaling");
        r.Function("void SetMethod(UpscaleMethod method)", asFUNCTION(SetMethod));
        r.Function("UpscaleMethod GetMethod()", asFUNCTION(GetMethod));
        r.Function("UpscaleMethod GetActiveMethod()", asFUNCTION(Upscaling::GetActiveMethod));
        r.Function("bool IsAvailable(UpscaleMethod method)", asFUNCTION(Upscaling::IsAvailable));
        r.Function("void SetQuality(UpscaleQuality quality)", asFUNCTION(SetQuality));
        r.Function("UpscaleQuality GetQuality()", asFUNCTION(GetQuality));
        r.Function("void SetSharpness(float sharpness)", asFUNCTION(SetSharpness));
        r.Function("float GetSharpness()", asFUNCTION(GetSharpness));
        r.Function("void SetRayReconstruction(bool isEnabled)", asFUNCTION(SetRayReconstruction));
        r.Function("bool GetRayReconstruction()", asFUNCTION(GetRayReconstruction));
        r.Function("bool IsRayReconstructionAvailable()", asFUNCTION(Upscaling::IsRayReconstructionAvailable));
        r.Function("bool IsRayReconstructionActive()", asFUNCTION(Upscaling::IsRayReconstructionActive));
        r.Function("void ResetHistory()", asFUNCTION(Upscaling::ResetHistory));
        r.Namespace("");
        return r.Succeeded();
    }
}
