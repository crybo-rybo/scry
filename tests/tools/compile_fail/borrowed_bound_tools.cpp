#include <scry/tool_registry.hpp>

namespace lamp_tools {
[[= scrydantic::tool{"Toggle the lamp"}]] inline bool toggle() { return true; }
} // namespace lamp_tools

// Bound tools hold move-only handlers, so the registry adopts a single
// BoundTool, a batch, or a ToolSet only as an rvalue rather than failing to
// copy them.
void register_tools(scry::ToolRegistry& registry,
                    scrydantic::BoundTool<scry::ToolCallContext>& tool,
                    scrydantic::ToolSet<>& set) {
  auto tools = scrydantic::bind<^^lamp_tools>();
  (void)registry.add(tools);
  (void)registry.add(tool);
  (void)registry.add(set);
}
