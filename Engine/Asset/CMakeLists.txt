# ============================================================================
# Genesis::Asset — Asset Management System
# ============================================================================
# Asset registry, handles, async loading, binary format.
# Dependency: Genesis::Core, Genesis::Platform (file I/O)
# ============================================================================

genesis_add_module(
    NAME Asset
    PCH Private/AssetPch.h
    SOURCES
        Private/AssetRegistry.cpp
        Private/AssetLoader.cpp
        Private/AssetImporter.cpp
        Private/GenaReader.cpp
        Private/MeshPrimitives.cpp
        Private/AssetID.cpp
        Private/AssetDescriptor.cpp
        Private/AssetDatabase.cpp
    HEADERS
        Include/Genesis/Asset/AssetHandle.h
        Include/Genesis/Asset/AssetRegistry.h
        Include/Genesis/Asset/AssetLoader.h
        Include/Genesis/Asset/AssetImporter.h
        Include/Genesis/Asset/ImportSettings.h
        Include/Genesis/Asset/GenaFormat.h
        Include/Genesis/Asset/GenaReader.h
        Include/Genesis/Asset/MeshPrimitives.h
        Include/Genesis/Asset/AssetID.h
        Include/Genesis/Asset/AssetDescriptor.h
        Include/Genesis/Asset/AssetDatabase.h
        Private/AssetPch.h
    PUBLIC_DEPS
        Genesis::Core
        Genesis::JobSystem
    PRIVATE_DEPS
        Genesis::Platform
)
