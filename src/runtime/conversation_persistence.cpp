#include "core/scrydantic.hpp"
#include "kernel/error.hpp"
#include "kernel/json_text.hpp"
#include "runtime/state.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <scry/error.hpp>
#include <scry/message.hpp>
#include <scrydantic/annotations.hpp>
#include <scrydantic/codec.hpp>
#include <scrydantic/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace scry {
namespace {

constexpr std::uint64_t conversation_document_version = 1;

// Private wire structs without default initializers, so scrydantic::decode()
// requires every member at every level and rejects unknown members.
struct[[= scrydantic::tag{"text"}]] WireTextBlock {
  std::string text;
};

struct[[= scrydantic::tag{"tool_call"}]] WireToolCallBlock {
  std::string id;
  std::string name;
  scrydantic::Json arguments;
};

struct[[= scrydantic::tag{"tool_result"}]] WireToolResultBlock {
  std::string tool_call_id;
  scrydantic::Json result;
  bool is_error;
};

using WireContentBlock =
    std::variant<WireTextBlock, WireToolCallBlock, WireToolResultBlock>;

struct WireMessage {
  Role role;
  std::vector<WireContentBlock> content;
};

struct WireDocument {
  std::vector<WireMessage> messages;
  std::string system_prompt;
  std::uint64_t version;
};

// The same document borrowed from a Conversation for encoding, member for member.
struct ConversationDocumentView {
  const std::vector<Message>& messages;
  std::string_view system_prompt;
  std::uint64_t version;
};

// Read before the document itself, so a document from another version reports its
// version rather than whatever shape difference it has from this one.
struct[[= scrydantic::ignore_unknown]] WireDocumentHeader {
  std::uint64_t version;
};

[[nodiscard]] Error invalid_document(std::string message) {
  return detail::make_error(ErrorCategory::invalid_config, std::move(message));
}

[[nodiscard]] Error invalid_document(const scrydantic::Error& error) {
  return invalid_document(
      detail::describe_codec_failure("Conversation document", error));
}

// ---- Wire conversion and canonical payloads ----------------------------------

[[nodiscard]] Result<ContentBlock> to_content_block(WireContentBlock block) {
  return std::visit(
      []<typename Block>(Block& value) -> Result<ContentBlock> {
        if constexpr (std::is_same_v<Block, WireTextBlock>) {
          return ContentBlock{TextBlock{.text = std::move(value.text)}};
        } else if constexpr (std::is_same_v<Block, WireToolCallBlock>) {
          auto arguments = detail::canonicalize_json(
              value.arguments, ErrorCategory::invalid_config,
              "Tool-call block field 'arguments' must be valid JSON");
          if (!arguments) {
            return std::unexpected(std::move(arguments.error()));
          }
          return ContentBlock{ToolCallBlock{
              .id = std::move(value.id),
              .name = std::move(value.name),
              .arguments = std::move(*arguments),
          }};
        } else {
          auto result = detail::canonicalize_json(
              value.result, ErrorCategory::invalid_config,
              "Tool-result block field 'result' must be valid JSON");
          if (!result) {
            return std::unexpected(std::move(result.error()));
          }
          return ContentBlock{ToolResultBlock{
              .tool_call_id = std::move(value.tool_call_id),
              .result = std::move(*result),
              .is_error = value.is_error,
          }};
        }
      },
      block);
}

[[nodiscard]] Result<std::vector<Message>>
to_messages(std::vector<WireMessage> wire_messages) {
  std::vector<Message> messages;
  messages.reserve(wire_messages.size());
  for (auto& wire : wire_messages) {
    Message message{.role = wire.role};
    message.content.reserve(wire.content.size());
    for (auto& wire_block : wire.content) {
      auto block = to_content_block(std::move(wire_block));
      if (!block) {
        return std::unexpected(std::move(block.error()));
      }
      message.content.push_back(std::move(*block));
    }
    messages.push_back(std::move(message));
  }
  return messages;
}

// ---- Semantic rules ----------------------------------------------------------

// What the codec cannot express: which role may carry which block, nonempty
// text and identifiers, and object arguments. Both directions apply them, so a
// document to_json() writes is one from_json() accepts. They are not constraints
// on the public message types, because they bind a stored document and not every
// Message a host builds.
[[nodiscard]] Status validate_block(const TextBlock& block, Role) {
  if (block.text.empty()) {
    return std::unexpected(
        invalid_document("Text block field 'text' must not be empty"));
  }
  return {};
}

[[nodiscard]] Status validate_block(const ToolCallBlock& block, const Role role) {
  if (role != Role::assistant) {
    return std::unexpected(
        invalid_document("Tool-call blocks require the assistant role"));
  }
  if (block.id.empty()) {
    return std::unexpected(
        invalid_document("Tool-call block field 'id' must not be empty"));
  }
  if (block.name.empty()) {
    return std::unexpected(
        invalid_document("Tool-call block field 'name' must not be empty"));
  }
  // Decoded arguments are canonical text by now, and encoding validates the
  // stored text as it splices it, so the first byte is all that is left to check.
  if (!detail::json_root_is_object(block.arguments.text)) {
    return std::unexpected(
        invalid_document("Tool-call block field 'arguments' must be an object"));
  }
  return {};
}

[[nodiscard]] Status validate_block(const ToolResultBlock& block, const Role role) {
  if (role != Role::user) {
    return std::unexpected(
        invalid_document("Tool-result blocks require the user role"));
  }
  if (block.tool_call_id.empty()) {
    return std::unexpected(
        invalid_document("Tool-result block field 'tool_call_id' must not be empty"));
  }
  return {};
}

[[nodiscard]] Status validate_messages(const std::vector<Message>& messages) {
  for (const auto& message : messages) {
    if (message.content.empty()) {
      return std::unexpected(
          invalid_document("Conversation message content must not be empty"));
    }
    for (const auto& block : message.content) {
      auto status = std::visit(
          [&message](const auto& value) { return validate_block(value, message.role); },
          block);
      if (!status) {
        return status;
      }
    }
  }
  return {};
}

} // namespace

Conversation::Conversation(std::shared_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

Conversation::~Conversation() = default;
Conversation::Conversation(Conversation&&) noexcept = default;
Conversation& Conversation::operator=(Conversation&&) noexcept = default;

// No ConversationConfig is rejected today; see the create() contract in
// include/scry/conversation.hpp before adding a check here.
Result<Conversation> Conversation::create(ConversationConfig config) {
  auto impl = std::make_shared<Impl>();
  impl->payload_bytes = config.system_prompt.size();
  impl->config = std::move(config);
  return Conversation{std::move(impl)};
}

bool Conversation::empty() const noexcept {
  return impl_ == nullptr || impl_->messages->empty();
}

std::size_t Conversation::message_count() const noexcept {
  return impl_ == nullptr ? 0 : impl_->messages->size();
}

const std::vector<Message>& Conversation::messages() const noexcept {
  static const std::vector<Message> none{};
  return impl_ == nullptr ? none : *impl_->messages;
}

const std::string& Conversation::system_prompt() const noexcept {
  static const std::string none{};
  return impl_ == nullptr ? none : impl_->config.system_prompt;
}

bool Conversation::busy() const noexcept { return impl_ != nullptr && impl_->busy; }

Result<scrydantic::Json> Conversation::to_json() const {
  if (impl_ == nullptr) {
    return std::unexpected(
        detail::make_error(ErrorCategory::invalid_state, "Conversation is inactive"));
  }
  if (auto status = validate_messages(*impl_->messages); !status) {
    return std::unexpected(std::move(status.error()));
  }
  auto encoded = scrydantic::encode(ConversationDocumentView{
      .messages = *impl_->messages,
      .system_prompt = impl_->config.system_prompt,
      .version = conversation_document_version,
  });
  if (!encoded) {
    return std::unexpected(invalid_document(encoded.error()));
  }
  return std::move(*encoded);
}

Result<Conversation> Conversation::from_json(const scrydantic::Json& json) {
  auto root = scrydantic::JsonView::parse(json);
  if (!root) {
    return std::unexpected(invalid_document(root.error()));
  }
  auto header = scrydantic::decode<WireDocumentHeader>(*root);
  if (!header) {
    return std::unexpected(invalid_document(header.error()));
  }
  if (header->version != conversation_document_version) {
    return std::unexpected(
        invalid_document("Conversation document version is not supported"));
  }
  auto document = scrydantic::decode<WireDocument>(*root);
  if (!document) {
    return std::unexpected(invalid_document(document.error()));
  }
  auto messages = to_messages(std::move(document->messages));
  if (!messages) {
    return std::unexpected(std::move(messages.error()));
  }
  if (auto status = validate_messages(*messages); !status) {
    return std::unexpected(std::move(status.error()));
  }

  auto impl = std::make_shared<Impl>();
  impl->config.system_prompt = std::move(document->system_prompt);
  // Every counted byte is resident in the parsed document, so the sum cannot
  // overflow; saturation only keeps the arithmetic obviously total.
  impl->payload_bytes = impl->config.system_prompt.size();
  for (const auto& message : *messages) {
    impl->payload_bytes = detail::saturating_payload_add(
        impl->payload_bytes, detail::message_payload_bytes(message));
  }
  *impl->messages = std::move(*messages);
  return Conversation{std::move(impl)};
}

} // namespace scry
