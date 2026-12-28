// PS5 Save Sync - factories of UI designs.
#pragma once
#include "app/concept.hpp"
#include <memory>
namespace hui::concepts
{
std::unique_ptr<app::Concept> make_savesync(app::Context &context);
}
