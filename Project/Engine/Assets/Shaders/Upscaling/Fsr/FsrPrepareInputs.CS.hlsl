// FSR 3.1 の工程（計算の中身は fsr3upscaler の AMD のシェーダ）
// 材料の下ごしらえ: 動きと深度を手前の物に合わせて広げ、明るさを取り出す
#include "FsrOptions.hlsli"

#define FSR3UPSCALER_BIND_SRV_INPUT_MOTION_VECTORS 0
#define FSR3UPSCALER_BIND_SRV_INPUT_DEPTH 1
#define FSR3UPSCALER_BIND_SRV_INPUT_COLOR 2
#define FSR3UPSCALER_BIND_UAV_DILATED_MOTION_VECTORS 0
#define FSR3UPSCALER_BIND_UAV_DILATED_DEPTH 1
#define FSR3UPSCALER_BIND_UAV_RECONSTRUCTED_PREV_NEAREST_DEPTH 2
#define FSR3UPSCALER_BIND_UAV_FARTHEST_DEPTH 3
#define FSR3UPSCALER_BIND_UAV_CURRENT_LUMA 4
#define FSR3UPSCALER_BIND_CB_FSR3UPSCALER 0

#include "fsr3upscaler/ffx_fsr3upscaler_callbacks_hlsl.h"
#include "fsr3upscaler/ffx_fsr3upscaler_common.h"
#include "fsr3upscaler/ffx_fsr3upscaler_prepare_inputs.h"

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    PrepareInputs(int2(dispatchThreadId.xy));
}
