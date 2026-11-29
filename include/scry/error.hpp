#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <scry/turn_id.hpp>
#include <scrydantic/error.hpp>
#include <string>
#include <vector>

namespace scry {

/// Programmatic categories for Scry-originated failures.
enum class ErrorCategory : std::uint8_t {
  /// Configuration or serialized state failed validation.
  invalid_config,
  /// An operation is invalid for the object's current state.
  invalid_state,
  /// A caller-supplied argument failed validation, including a duplicate tool name.
  invalid_argument,
  /// A Conversation already has a queued or active turn.
  busy,
  /// Provider authentication failed.
  authentication,
  /// The provider rejected the request because of a rate limit.
  rate_limit,
  /// A network or transport operation failed.
  network,
  /// Provider output violated the selected wire protocol.
  protocol,
  /// A configured admission, payload, or memory bound was exceeded.
  resource_limit,
  /// Tool dispatch, arguments, or results were invalid.
  tool,
  /// A turn requested more tool rounds than Config::max_tool_rounds permits.
  max_tool_rounds,
  /// The turn was cancelled cooperatively.
  cancelled,
};

/// Error value used across every public fallible operation.
///
/// Provider-supplied fields are sanitized before they reach this boundary. API keys,
/// auth headers, prompt content, and tool content are never intentionally included.
/// `model_message` is the one field a host fills itself, and Scry forwards it
/// verbatim to the provider; the worker's API-key redaction runs on attempt errors,
/// not on tool results, so the host owns secret hygiene there.
struct Error {
  // Keep the scalar header together: Error is carried by value through expected
  // and event queues, so separating these fields adds padding to every instance.
  /// Programmatic category.
  ErrorCategory category{ErrorCategory::invalid_state};
  /// Whether retrying may succeed. Scry retries automatically only before semantic
  /// output.
  bool retryable{false};
  /// HTTP status of the provider response that produced this error, or zero when
  /// the failure did not come from an HTTP response.
  std::uint16_t http_status{};
  /// One-based request attempt number, or zero when no request was attempted.
  std::uint32_t attempt{};
  /// Human-readable Scry diagnostic.
  std::string message{};
  /// Sanitized provider diagnostic, when one is safe and available.
  std::string provider_detail{};
  /// Provider-requested retry delay, when supplied and valid.
  std::optional<std::chrono::milliseconds> retry_after{};
  /// Correlated turn, when the failure belongs to an accepted turn.
  std::optional<TurnId> turn_id{};
  /// Sanitized provider request identifier, when available.
  std::string provider_request_id{};
  /// Text a tool handler wants the model to see. Empty means the model receives
  /// Scry's fixed diagnostic, "tool handler returned an error". Bounded by
  /// ResourceLimits::max_tool_result_bytes; a value too large for it is replaced by
  /// the generic "tool execution failed". Scrydantic fills it for schema-derived
  /// decode failures; Scry never fills it from exception text or from `message`.
  std::string model_message{};
  /// What a strict decode of model output found wrong, as data: one
  /// scrydantic::Issue for each problem with a reflected tool's arguments or a
  /// typed answer, each with its kind, JSON path, and reason, at most
  /// scrydantic::max_issues. A rejection by a constraint, a scrydantic::check
  /// validator, or a [[= scrydantic::validator]] member function is an issue
  /// too. Empty for every other failure.
  std::vector<scrydantic::Issue> issues{};
};

/// Builds an ErrorCategory::tool error whose message reaches the model.
///
/// This is for the callables that return a scry::Result: a dynamic tool's handler
/// and a hand-written AnswerValidator. A reflected tool or a validator
/// (scrydantic::check or a [[= scrydantic::validator]] member function) returns a
/// scrydantic::Result instead, and refuses with `return scrydantic::fail(...)`,
/// which wraps scrydantic::tool_error() / scrydantic::rejection() in
/// `std::unexpected`. It takes the same two texts as this one, and Scry gives its
/// error a category.
///
/// An empty `host_message` copies `model_message` into `Error::message`, so a
/// handler that wants one diagnostic writes it once.
/// @param model_message Text forwarded to the model inside the tool error result.
/// @param host_message Host-side diagnostic kept in Error::message; empty copies
/// model_message.
/// @return An ErrorCategory::tool error carrying both texts.
[[nodiscard]] Error tool_error(std::string model_message,
                               std::string host_message = {});

/// Reports a Scrydantic failure as an ErrorCategory::tool error.
///
/// A scrydantic::Error has no category. This keeps its `message`, its
/// `model_message`, and its `issues`, and files it as a tool error, which is what
/// Scry does with the failure of a reflected tool. Use it in a callable that
/// returns a scry::Result and calls Scrydantic itself: a dynamic tool's handler,
/// or a hand-written AnswerValidator, that decodes its JSON with
/// scrydantic::decode<T>() forwards a failure in one line, and the model reads
/// the same path-and-reason lines that a reflected tool would have given it.
/// @param error Failure of a Scrydantic operation, such as a strict decode.
/// @return An ErrorCategory::tool error carrying the same texts and issues.
[[nodiscard]] Error tool_error(scrydantic::Error error);

/// Result of a fallible Scry operation.
template <typename T> using Result = std::expected<T, Error>;

/// Result of a fallible operation that returns no value on success.
using Status = Result<void>;

} // namespace scry
