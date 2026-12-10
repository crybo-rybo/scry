#pragma once

#include <memory>
#include <scry/turn_id.hpp>
#include <utility>

namespace scry {

namespace detail {

/// Internal control interface implemented by TurnRoute.
class TurnControl {
public:
  virtual ~TurnControl() = default;

  [[nodiscard]] virtual bool finished() const noexcept = 0;
  [[nodiscard]] virtual bool cancel() noexcept = 0;
  [[nodiscard]] virtual bool disconnect() noexcept = 0;
  virtual void detach() noexcept = 0;
};

} // namespace detail

/// Move-only control handle for one accepted agentic exchange.
///
/// Callbacks belong to the accepted exchange and are supplied to Harness::send(), so
/// this handle only identifies the turn, cancels its work, and disconnects its
/// delivery. Dropping it detaches without cancelling or blocking: the turn continues,
/// successful history still commits, and the TurnCallbacks supplied at send remain
/// deliverable.
class Turn final {
public:
  /// Detaches from the turn without cancelling it.
  ~Turn() {
    if (const auto route = route_.lock()) {
      route->detach();
    }
  }

  /// Moves attachment and cancellation control to another handle.
  Turn(Turn&& other) noexcept
      : id_(std::exchange(other.id_, TurnId{})), route_(std::move(other.route_)) {}

  /// Detaches from the current turn and takes another handle's attachment.
  /// @return This Turn handle.
  Turn& operator=(Turn&& other) noexcept {
    if (this == &other) {
      return *this;
    }
    if (const auto route = route_.lock()) {
      route->detach();
    }
    id_ = std::exchange(other.id_, TurnId{});
    route_ = std::move(other.route_);
    return *this;
  }

  /// Turn handles are not copyable.
  Turn(const Turn&) = delete;

  /// Turn handles are not copy-assignable.
  Turn& operator=(const Turn&) = delete;

  /// Returns the immutable identifier assigned when the turn was accepted.
  /// @return Accepted-turn identifier.
  [[nodiscard]] TurnId id() const noexcept { return id_; }

  /// Reports whether this turn has reached its terminal outcome.
  ///
  /// True once the terminal Completion or Error has been delivered to
  /// TurnCallbacks::on_finished, or once Harness::update() has processed the terminal
  /// event when no on_finished was supplied. A moved-from handle and a handle whose
  /// Harness is gone both report true, so a poll loop always terminates.
  /// @return true when nothing more will be delivered for this turn.
  [[nodiscard]] bool finished() const noexcept {
    const auto route = route_.lock();
    return route == nullptr || route->finished();
  }

  /// Requests cooperative cancellation.
  ///
  /// Cancellation leaves callbacks attached. When it takes effect, the terminal
  /// outcome is an Error whose category is ErrorCategory::cancelled. An outcome
  /// already produced by the worker is not reversed.
  /// @return true only when this call issued the cancellation request; false if
  /// cancellation was already requested, the turn was terminal, the handle is moved
  /// from, or the Harness is gone.
  /// @see disconnect()
  bool cancel() noexcept {
    if (const auto route = route_.lock()) {
      return route->cancel();
    }
    return false;
  }

  /// Clears every callback supplied to Harness::send() for this turn.
  ///
  /// The turn keeps running: it still issues requests, still dispatches registered tool
  /// handlers, still commits history on success and rolls it back on failure or
  /// cancellation, and still clears the Conversation's busy state. Nothing reaches the
  /// host afterwards — no text deltas, no tool-call observations, and no on_finished —
  /// and events already queued for the turn are released on the next Harness::update().
  /// finished() therefore reports true as soon as the terminal event is processed,
  /// since no delivery remains to wait for.
  ///
  /// This is the complement of cancel(): cancel() stops the work and still reports the
  /// cancellation, disconnect() keeps the work and stops the reporting. A host that
  /// wants neither calls both, in either order.
  /// @return true only when this call cleared the callbacks of a turn that had not yet
  /// delivered its terminal outcome; false on a second call, on a finished turn, on a
  /// moved-from handle, and once the Harness is gone.
  /// @see cancel()
  bool disconnect() noexcept {
    if (const auto route = route_.lock()) {
      return route->disconnect();
    }
    return false;
  }

private:
  Turn(TurnId id, std::weak_ptr<detail::TurnControl> route) noexcept
      : id_(id), route_(std::move(route)) {}

  TurnId id_{};
  std::weak_ptr<detail::TurnControl> route_{};

  friend class Harness;
};

} // namespace scry
