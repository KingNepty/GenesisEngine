#pragma once

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

void BuildDefaultEntityBaseName(ECS::Entity entity,
                                ECS::Registry& registry,
                                char* outName,
                                usize outNameSize);

void BuildEntityDisplayName(ECS::Entity entity,
                            ECS::Registry& registry,
                            char* outName,
                            usize outNameSize);

void AssignUniqueEntityName(ECS::Entity entity,
                            ECS::Registry& registry,
                            const char* desiredBaseName);

} // namespace Genesis::Editor
