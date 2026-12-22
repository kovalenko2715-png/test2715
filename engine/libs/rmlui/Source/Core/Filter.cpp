#include "../../Include/RmlUi/Core/Filter.h"
#include "../../Include/RmlUi/Core/RenderManager.h"

namespace Rml {

Filter::Filter() {}

Filter::~Filter() {}

void Filter::ExtendInkOverflow(Element* /*element*/, Rectanglef& /*scissor_region*/) const {}

bool Filter::GetColourScale(float& /*scale*/) const
{
	return false;
}

FilterInstancer::FilterInstancer() {}

FilterInstancer::~FilterInstancer() {}

} // namespace Rml
