// PS5 Save Sync - the single screen of the application.
#include "concepts/concepts.hpp"
namespace hui::app
{
std::span<const ConceptFactory> concept_registry()
{
    static constexpr ConceptFactory kFactories[] = {
        concepts::make_savesync,
    };
    return kFactories;
}
}
