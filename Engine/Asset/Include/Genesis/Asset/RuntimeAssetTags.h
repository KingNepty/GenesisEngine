#pragma once

namespace Genesis::Asset
{

// AssetRegistry keys imported runtime data by path + type. All systems that
// touch the same .gena runtime path must use the same tag type.
struct GenaRuntimeAssetTag
{
};

} // namespace Genesis::Asset