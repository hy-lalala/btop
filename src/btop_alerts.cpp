// SPDX-License-Identifier: Apache-2.0

#include "btop_alerts.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <mutex>
#include <utility>

#include <fmt/format.h>

#include "btop_config.hpp"
#include "btop_log.hpp"

namespace Alerts {

	namespace {
		constexpr std::size_t kMaxHistory = 20;

		struct CoordinatorState {
			std::mutex mtx;
			Monitor monitor;
			std::deque<AlertLogEntry> log;
		};

		CoordinatorState& coordinator() {
			static CoordinatorState state;
			return state;
		}
	}

	EvalResult Monitor::evaluate(
		bool enabled,
		const std::array<int, 3>& thresholds,
		const std::array<MetricReading, 3>& readings,
		uint64_t now_ms,
		bool bell_enabled
	) {
		EvalResult result;
		bool triggered_transition = false;

		for (std::size_t i = 0; i < 3; ++i) {
			const auto metric = static_cast<Metric>(i);
			auto& snap = snapshots_[i];
			const AlertState prev = snap.state;
			const int threshold = thresholds[i];
			const auto& reading = readings[i];

			snap.threshold = threshold;
			snap.detail = reading.detail;

			if (not enabled or threshold <= 0) {
				snap.state = AlertState::Disabled;
				if (reading.percent.has_value()) {
					snap.value = std::clamp(*reading.percent, 0, 100);
				} else {
					snap.value.reset();
				}
				snap.triggered_at_ms = 0;
			}
			else if (not reading.percent.has_value()) {
				snap.state = AlertState::Normal;
				snap.value.reset();
				snap.triggered_at_ms = 0;
			}
			else {
				const int val = std::clamp(*reading.percent, 0, 100);
				snap.value = val;

				if (prev == AlertState::Triggered) {
					const int clear_below = std::max(0, threshold - kHysteresisPct);
					if (val < clear_below) {
						snap.state = AlertState::Normal;
						snap.triggered_at_ms = 0;
					} else {
						snap.state = AlertState::Triggered;
					}
				}
				else {
					if (val >= threshold) {
						snap.state = AlertState::Triggered;
						snap.triggered_at_ms = now_ms;
					} else {
						snap.state = AlertState::Normal;
						snap.triggered_at_ms = 0;
					}
				}
			}

			const AlertState next = snap.state;
			if (prev != next and (next == AlertState::Triggered or (prev == AlertState::Triggered and next == AlertState::Normal))) {
				result.transitions.push_back(TransitionEvent{
					.metric = metric,
					.prev = prev,
					.next = next,
					.value = snap.value.value_or(0),
					.threshold = threshold,
					.detail = reading.detail,
				});
				if (next == AlertState::Triggered) {
					triggered_transition = true;
				}
			}
		}

		if (bell_enabled and triggered_transition
			and (not last_bell_ms_.has_value() or (now_ms >= *last_bell_ms_ and now_ms - *last_bell_ms_ >= kBellCooldownMs))) {
			result.should_bell = true;
			last_bell_ms_ = now_ms;
		}

		return result;
	}

	const MetricSnapshot& Monitor::get(Metric m) const noexcept {
		return snapshots_[std::to_underlying(m)];
	}

	bool Monitor::any_triggered() const noexcept {
		return std::ranges::any_of(snapshots_, [](const MetricSnapshot& snap) {
			return snap.state == AlertState::Triggered;
		});
	}

	EvalResult update(const std::array<MetricReading, 3>& readings, uint64_t now_ms) {
		const bool enabled = Config::getB("alert_enabled");
		const bool bell_enabled = Config::getB("alert_bell");
		const std::array<int, 3> thresholds = {
			Config::getI("alert_cpu_threshold"),
			Config::getI("alert_mem_threshold"),
			Config::getI("alert_gpu_threshold"),
		};

		auto& state = coordinator();
		std::lock_guard lock{state.mtx};
		auto result = state.monitor.evaluate(enabled, thresholds, readings, now_ms, bell_enabled);

		for (const auto& ev : result.transitions) {
			const auto detail_suffix = ev.detail.empty() ? std::string{} : fmt::format(" ({})", ev.detail);
			if (ev.next == AlertState::Triggered) {
				Logger::warning(
					"Resource alert triggered: {} usage at {}% (threshold {}%){}",
					label(ev.metric), ev.value, ev.threshold, detail_suffix
				);
			}
			else if (ev.next == AlertState::Normal) {
				Logger::info(
					"Resource alert cleared: {} usage at {}% (threshold {}%){}",
					label(ev.metric), ev.value, ev.threshold, detail_suffix
				);
			}

			state.log.push_back(AlertLogEntry{
				.timestamp_ms = now_ms,
				.metric = ev.metric,
				.state = ev.next,
				.value = ev.value,
				.threshold = ev.threshold,
				.detail = ev.detail,
			});
			while (state.log.size() > kMaxHistory) {
				state.log.pop_front();
			}
		}

		return result;
	}

	MetricSnapshot snapshot(Metric m) {
		auto& state = coordinator();
		std::lock_guard lock{state.mtx};
		return state.monitor.get(m);
	}

	std::array<MetricSnapshot, 3> all_snapshots() {
		auto& state = coordinator();
		std::lock_guard lock{state.mtx};
		return {
			state.monitor.get(Metric::Cpu),
			state.monitor.get(Metric::Mem),
			state.monitor.get(Metric::Gpu),
		};
	}

	bool any_triggered() {
		auto& state = coordinator();
		std::lock_guard lock{state.mtx};
		return state.monitor.any_triggered();
	}

	std::vector<AlertLogEntry> history() {
		auto& state = coordinator();
		std::lock_guard lock{state.mtx};
		return {state.log.begin(), state.log.end()};
	}

}
