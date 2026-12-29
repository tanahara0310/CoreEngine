// FSR 3.1 の工程（計算の中身は fsr3upscaler の AMD のシェーダ）
// 陰りの変化 2: 明るさが変わった所を決める
#include "FsrOptions.hlsli"

#define FSR3UPSCALER_BIND_SRV_SPD_MIPS 0
#define FSR3UPSCALER_BIND_UAV_SHADING_CHANGE 0
#define FSR3UPSCALER_BIND_CB_FSR3UPSCALER 0

#include "fsr3upscaler/ffx_fsr3upscaler_callbacks_hlsl.h"
#include "fsr3upscaler/ffx_fsr3upscaler_common.h"
#include "fsr3upscaler/ffx_fsr3upscaler_shading_change.h"

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    ShadingChange(int2(dispatchThreadId.xy));
}
