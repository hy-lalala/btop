// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Alerts {

	enum class Metric : std::uint8_t { Cpu = 0, Mem = 1, Gpu = 2 };

	enum class AlertState : std::uint8_t { Disabled, Normal, Triggered };

	struct MetricReading {
		std::optional<int> percent;
		std::string detail;
	};

	struct MetricSnapshot {
		int threshold = 0;
		std::optional<int> value;
		AlertState state = AlertState::Disabled;
		std::string detail;
		uint64_t triggered_at_ms = 0;
	};

	struct TransitionEvent {
		Metric metric;
		AlertState prev;
		AlertState next;
		int value;
		int threshold;
		std::string detail;
	};

	struct EvalResult {
		std::vector<TransitionEvent> transitions;
		bool should_bell = false;
	};

	struct AlertLogEntry {
		uint64_t timestamp_ms = 0;
		Metric metric;
		AlertState state;
		int value;
		int threshold;
		std::string detail;
	};

	class Monitor {
	public:
		static constexpr int kHysteresisPct = 5;
		static constexpr uint64_t kBellCooldownMs = 30'000;

		EvalResult evaluate(
			bool enabled,
			const std::array<int, 3>& thresholds,
			const std::array<MetricReading, 3>& readings,
			uint64_t now_ms,
			bool bell_enabled
		);

		[[nodiscard]] const MetricSnapshot& get(Metric m) const noexcept;
		[[nodiscard]] bool any_triggered() const noexcept;

	private:
		std::array<MetricSnapshot, 3> snapshots_{};
		std::optional<uint64_t> last_bell_ms_;
	};

	EvalResult update(const std::array<MetricReading, 3>& readings, uint64_t now_ms);

	[[nodiscard]] MetricSnapshot snapshot(Metric m);
	[[nodiscard]] std::array<MetricSnapshot, 3> all_snapshots();
	[[nodiscard]] bool any_triggered();
	[[nodiscard]] std::vector<AlertLogEntry> history();

	[[nodiscard]] constexpr std::string_view label(Metric m) noexcept {
		switch (m) {
			case Metric::Cpu: return "CPU";
			case Metric::Mem: return "RAM";
			case Metric::Gpu: return "GPU";
		}
		std::unreachable();
	}

	[[nodiscard]] constexpr std::string_view state_label(AlertState s) noexcept {
		switch (s) {
			case AlertState::Disabled: return "OFF";
			case AlertState::Normal: return "OK";
			case AlertState::Triggered: return "ALERT";
		}
		std::unreachable();
	}

}
