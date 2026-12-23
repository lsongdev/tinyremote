#include "WgcTrayBridge.h"

namespace tv {
struct WgcBridgeClient::State {};
WgcBridgeClient::WgcBridgeClient(std::unique_ptr<State> state) : state_(std::move(state)) {}
WgcBridgeClient::~WgcBridgeClient() = default;
uint32_t WgcBridgeClient::probeServerPid() { return 0; }
std::unique_ptr<WgcBridgeClient> WgcBridgeClient::connect(ID3D11Device*, LUID,
    const std::wstring&, UINT, UINT, bool, bool, BridgeConnectStatus* status) {
    if (status) *status = BridgeConnectStatus::Unsupported;
    return {};
}
BridgeResult WgcBridgeClient::read(unsigned, bool, const std::function<bool(ID3D11Texture2D*)>&) {
    return BridgeResult::Disconnected;
}
} // namespace tv
