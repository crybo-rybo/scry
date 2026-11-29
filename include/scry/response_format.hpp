#pragma once

#include <memory>
#include <optional>
#include <scry/error.hpp>
#include <scry/events.hpp>
#include <scrydantic/codec.hpp>
#include <scrydantic/decode_options.hpp>
#include <scrydantic/diagnostics.hpp>
#include <scrydantic/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace scry {

namespace detail {

/// Reports a decode failure of a typed answer as Scry reports a rejected answer:
/// ErrorCategory::invalid_argument, with Scrydantic's host and model texts and
/// its structured issues.
[[nodiscard]] inline Error answer_error(scrydantic::Error error) {
  auto reported = tool_error(std::move(error));
  reported.category = ErrorCategory::invalid_argument;
  return reported;
}

} // namespace detail

/// Builds the response format a typed turn asks for: the model answers with an
/// `Answer`.
///
/// The response tool is named `respond` and carries Scry's default description,
/// its input schema is scrydantic::input_schema_v<Answer>, and its validator
/// decodes each candidate answer with scrydantic::decode<Answer>() under
/// `options` (strict by default; `options` never changes the generated schema). A
/// rejected answer is an ErrorCategory::invalid_argument error whose
/// model_message names each JSON path at fault and what the schema, a constraint,
/// or a validator (scrydantic::check or scrydantic::validator) required there,
/// exactly as a reflected tool-argument failure does, so the model can correct
/// itself. Its `issues` list
/// the same problems as data. Harness::send<Answer>() and Harness::ask<Answer>() use
/// this; call it directly to rename the response tool or reword its description before
/// passing it to Harness::send_structured(). Completion::structured is the answer as
/// the model sent it, so a host that decodes it itself under coercing options must
/// decode with the same options.
///
/// The template is unconstrained so that a rejected type fails with a diagnostic
/// naming the offending member and the reason; scrydantic::ToolArguments is the
/// SFINAE-friendly form of the same check.
/// @tparam Answer Complete reflected answer aggregate satisfying
/// scrydantic::ToolArguments, since a provider's tool input is always a JSON
/// object.
/// @param options What answer decoding accepts beyond strict rules; strict by
/// default. Does not change the generated schema.
/// @return The response format.
template <typename Answer>
[[nodiscard]] ResponseFormat response_format(scrydantic::DecodeOptions options = {});

namespace detail {

/// The answer a typed turn's validator accepted, beside the JSON it was decoded
/// from. Harness::ask<Answer>() and Harness::send<Answer>() report it rather than
/// decoding the answer again: a second decode would run the Answer's
/// scrydantic::check and scrydantic::validator checks a second time, and one that
/// reads host state could refuse an answer the turn has already committed.
template <typename Answer> struct AcceptedAnswer {
  scrydantic::Json json;
  Answer value;
};

/// response_format<Answer>(), keeping each answer its validator accepts in
/// `accepted` when that is not null. The validator runs on the host thread that
/// pumps the turn, so the slot needs no lock.
template <typename Answer>
[[nodiscard]] ResponseFormat
keeping_response_format(std::shared_ptr<std::optional<AcceptedAnswer<Answer>>> accepted,
                        scrydantic::DecodeOptions options = {}) {
  return ResponseFormat{
      .schema =
          scrydantic::Json{.text = std::string{scrydantic::input_schema_v<Answer>}},
      .validate = [accepted = std::move(accepted),
                   options](const scrydantic::Json& answer) -> Status {
        auto decoded = scrydantic::decode<Answer>(answer, options);
        if (!decoded) {
          return std::unexpected(answer_error(std::move(decoded.error())));
        }
        if (accepted != nullptr) {
          accepted->emplace(
              AcceptedAnswer<Answer>{.json = answer, .value = std::move(*decoded)});
        }
        return {};
      },
  };
}

/// What a typed turn reports to the host: the answer beside its completion.
///
/// `accepted` is the slot that keeping_response_format<Answer>() filled for this
/// turn. Its value is used when it is the answer the completion carries, which it
/// always is for a turn that completed; otherwise the answer is decoded from
/// Completion::structured under `options`.
template <typename Answer>
[[nodiscard]] Result<Answered<Answer>>
answered(Result<Completion> completion, std::optional<AcceptedAnswer<Answer>>& accepted,
         scrydantic::DecodeOptions options = {}) {
  if (!completion) {
    return std::unexpected(std::move(completion.error()));
  }
  if (!completion->structured) {
    return std::unexpected(Error{
        .category = ErrorCategory::invalid_state,
        .message = "a typed turn completed without an answer",
    });
  }
  if (accepted && accepted->json.text == completion->structured->text) {
    return Answered<Answer>{
        .value = std::move(accepted->value),
        .completion = std::move(*completion),
    };
  }
  auto value = scrydantic::decode<Answer>(*completion->structured, options);
  if (!value) {
    return std::unexpected(answer_error(std::move(value.error())));
  }
  return Answered<Answer>{
      .value = std::move(*value),
      .completion = std::move(*completion),
  };
}

} // namespace detail

template <typename Answer>
ResponseFormat response_format(scrydantic::DecodeOptions options) {
  constexpr std::string_view problem = scrydantic::tool_arguments_diagnostic<Answer>();
  static_assert(problem.empty(), problem);
  if constexpr (!problem.empty()) {
    return {};
  } else {
    return detail::keeping_response_format<Answer>(nullptr, options);
  }
}

} // namespace scry
