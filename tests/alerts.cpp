// SPDX-License-Identifier: Apache-2.0

#include <array>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "btop_alerts.hpp"
#include "btop_config.hpp"

#ifdef BTOP_STANDALONE_TEST

namespace {
	struct TestCase {
		const char* name;
		void (*fn)();
	};

	std::vector<TestCase>& registry() {
		static std::vector<TestCase> tests;
		return tests;
	}

	int g_failures = 0;

	struct Registrar {
		Registrar(const char* name, void (*fn)()) {
			registry().push_back({name, fn});
		}
	};

	template <typename A, typename B>
	void check_eq(const A& a, const B& b, const char* expr_a, const char* expr_b, int line) {
		if (not (a == b)) {
			std::cerr << "FAIL line " << line << ": " << expr_a << " == " << expr_b << '\n';
			++g_failures;
		}
	}

	void check_bool(bool cond, const char* expr, bool expected, int line) {
		if (cond != expected) {
			std::cerr << "FAIL line " << line << ": expected " << (expected ? "true" : "false")
					  << " for " << expr << '\n';
			++g_failures;
		}
	}
}

#define TEST(suite, name) \
	static void suite##_##name(); \
	static Registrar reg_##suite##_##name(#suite "." #name, &suite##_##name); \
	static void suite##_##name()

#define EXPECT_EQ(a, b) check_eq((a), (b), #a, #b, __LINE__)
#define EXPECT_TRUE(cond) check_bool(static_cast<bool>(cond), #cond, true, __LINE__)
#define EXPECT_FALSE(cond) check_bool(static_cast<bool>(cond), #cond, false, __LINE__)
#define ASSERT_EQ(a, b) do { check_eq((a), (b), #a, #b, __LINE__); if ((a) != (b)) return; } while (0)
#define ASSERT_TRUE(cond) do { check_bool(static_cast<bool>(cond), #cond, true, __LINE__); if (not (cond)) return; } while (0)

#else
#include <gtest/gtest.h>
#endif

namespace {

	std::array<Alerts::MetricReading, 3> make_readings(
		std::optional<int> cpu,
		std::optional<int> mem,
		std::optional<int> gpu,
		std::string gpu_detail = ""
	) {
		return {{
			{cpu, ""},
			{mem, ""},
			{gpu, std::move(gpu_detail)},
		}};
	}

}

TEST(alerts, labels_and_state_labels) {
	EXPECT_EQ(Alerts::label(Alerts::Metric::Cpu), "CPU");
	EXPECT_EQ(Alerts::label(Alerts::Metric::Mem), "RAM");
	EXPECT_EQ(Alerts::label(Alerts::Metric::Gpu), "GPU");

	EXPECT_EQ(Alerts::state_label(Alerts::AlertState::Disabled), "OFF");
	EXPECT_EQ(Alerts::state_label(Alerts::AlertState::Normal), "OK");
	EXPECT_EQ(Alerts::state_label(Alerts::AlertState::Triggered), "ALERT");
}

TEST(alerts, triggers_at_threshold) {
	Alerts::Monitor mon;
	const std::array<int, 3> thresholds{90, 90, 90};

	auto res1 = mon.evaluate(true, thresholds, make_readings(89, 50, 10), 1000, true);
	EXPECT_TRUE(res1.transitions.empty());
	EXPECT_FALSE(res1.should_bell);
	EXPECT_FALSE(mon.any_triggered());
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Normal);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).value, std::optional<int>{89});
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 0ULL);

	auto res2 = mon.evaluate(true, thresholds, make_readings(90, 50, 10), 2000, true);
	ASSERT_EQ(res2.transitions.size(), 1U);
	EXPECT_EQ(res2.transitions[0].metric, Alerts::Metric::Cpu);
	EXPECT_EQ(res2.transitions[0].prev, Alerts::AlertState::Normal);
	EXPECT_EQ(res2.transitions[0].next, Alerts::AlertState::Triggered);
	EXPECT_EQ(res2.transitions[0].value, 90);
	EXPECT_EQ(res2.transitions[0].threshold, 90);
	EXPECT_TRUE(res2.should_bell);
	EXPECT_TRUE(mon.any_triggered());
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 2000ULL);
}

TEST(alerts, hysteresis_prevents_flap_and_recovers_below_margin) {
	Alerts::Monitor mon;
	const std::array<int, 3> thresholds{90, 90, 90};

	auto res1 = mon.evaluate(true, thresholds, make_readings(92, 40, 20), 1000, false);
	ASSERT_EQ(res1.transitions.size(), 1U);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 1000ULL);

	for (int pct : {89, 86, 85}) {
		auto res_hold = mon.evaluate(true, thresholds, make_readings(pct, 40, 20), 2000, false);
		EXPECT_TRUE(res_hold.transitions.empty());
		EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);
		EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 1000ULL);
	}

	auto res_clear = mon.evaluate(true, thresholds, make_readings(84, 40, 20), 3000, false);
	ASSERT_EQ(res_clear.transitions.size(), 1U);
	EXPECT_EQ(res_clear.transitions[0].metric, Alerts::Metric::Cpu);
	EXPECT_EQ(res_clear.transitions[0].prev, Alerts::AlertState::Triggered);
	EXPECT_EQ(res_clear.transitions[0].next, Alerts::AlertState::Normal);
	EXPECT_EQ(res_clear.transitions[0].value, 84);
	EXPECT_FALSE(mon.any_triggered());
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Normal);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 0ULL);

	Alerts::Monitor low_mon;
	(void)low_mon.evaluate(true, {3, 6, 90}, make_readings(5, 6, 0), 100, false);
	auto low_res = low_mon.evaluate(true, {3, 6, 90}, make_readings(0, 0, 0), 200, false);
	EXPECT_EQ(low_mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);
	EXPECT_EQ(low_mon.get(Alerts::Metric::Mem).state, Alerts::AlertState::Normal);
	ASSERT_EQ(low_res.transitions.size(), 1U);
	EXPECT_EQ(low_res.transitions[0].metric, Alerts::Metric::Mem);
}

TEST(alerts, disabled_and_clamping_rules) {
	Alerts::Monitor mon;
	(void)mon.evaluate(true, {80, 80, 80}, make_readings(150, 85, -10), 1000, true);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).value, std::optional<int>{100});
	EXPECT_EQ(mon.get(Alerts::Metric::Gpu).value, std::optional<int>{0});
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);

	auto res_zero = mon.evaluate(true, {80, 0, 80}, make_readings(95, 99, 10), 2000, true);
	EXPECT_TRUE(res_zero.transitions.empty());
	EXPECT_EQ(mon.get(Alerts::Metric::Mem).state, Alerts::AlertState::Disabled);
	EXPECT_EQ(mon.get(Alerts::Metric::Mem).value, std::optional<int>{99});
	EXPECT_EQ(mon.get(Alerts::Metric::Mem).triggered_at_ms, 0ULL);

	auto res_off = mon.evaluate(false, {80, 80, 80}, make_readings(120, -5, std::nullopt), 3000, true);
	EXPECT_TRUE(res_off.transitions.empty());
	EXPECT_FALSE(res_off.should_bell);
	EXPECT_FALSE(mon.any_triggered());
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Disabled);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).value, std::optional<int>{100});
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 0ULL);
	EXPECT_EQ(mon.get(Alerts::Metric::Mem).state, Alerts::AlertState::Disabled);
	EXPECT_EQ(mon.get(Alerts::Metric::Mem).value, std::optional<int>{0});
	EXPECT_EQ(mon.get(Alerts::Metric::Gpu).state, Alerts::AlertState::Disabled);
	EXPECT_FALSE(mon.get(Alerts::Metric::Gpu).value.has_value());
}

TEST(alerts, missing_reading_keeps_normal_without_triggering) {
	Alerts::Monitor mon;
	const std::array<int, 3> thresholds{90, 90, 90};

	auto res1 = mon.evaluate(true, thresholds, make_readings(std::nullopt, 50, std::nullopt), 1000, true);
	EXPECT_TRUE(res1.transitions.empty());
	EXPECT_FALSE(res1.should_bell);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Normal);
	EXPECT_FALSE(mon.get(Alerts::Metric::Cpu).value.has_value());
	EXPECT_EQ(mon.get(Alerts::Metric::Gpu).state, Alerts::AlertState::Normal);
	EXPECT_FALSE(mon.get(Alerts::Metric::Gpu).value.has_value());

	(void)mon.evaluate(true, thresholds, make_readings(95, 50, 20), 2000, false);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Triggered);
	auto res2 = mon.evaluate(true, thresholds, make_readings(std::nullopt, 50, 20), 3000, false);
	ASSERT_EQ(res2.transitions.size(), 1U);
	EXPECT_EQ(res2.transitions[0].prev, Alerts::AlertState::Triggered);
	EXPECT_EQ(res2.transitions[0].next, Alerts::AlertState::Normal);
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).state, Alerts::AlertState::Normal);
	EXPECT_FALSE(mon.get(Alerts::Metric::Cpu).value.has_value());
	EXPECT_EQ(mon.get(Alerts::Metric::Cpu).triggered_at_ms, 0ULL);
}

TEST(alerts, bell_respects_cooldown_and_bell_flag) {
	Alerts::Monitor mon;
	const std::array<int, 3> thresholds{90, 90, 90};

	auto res_muted = mon.evaluate(true, thresholds, make_readings(95, 20, 20), 0, false);
	EXPECT_EQ(res_muted.transitions.size(), 1U);
	EXPECT_FALSE(res_muted.should_bell);

	auto res_first_bell = mon.evaluate(true, thresholds, make_readings(95, 95, 20), 0, true);
	EXPECT_EQ(res_first_bell.transitions.size(), 1U);
	EXPECT_TRUE(res_first_bell.should_bell);

	auto res_cooldown = mon.evaluate(true, thresholds, make_readings(95, 95, 95), 29'999, true);
	EXPECT_EQ(res_cooldown.transitions.size(), 1U);
	EXPECT_FALSE(res_cooldown.should_bell);

	(void)mon.evaluate(true, thresholds, make_readings(95, 95, 10), 29'999, true);
	auto res_after = mon.evaluate(true, thresholds, make_readings(95, 95, 95), 30'000, true);
	EXPECT_EQ(res_after.transitions.size(), 1U);
	EXPECT_TRUE(res_after.should_bell);
}

TEST(alerts, multi_gpu_detail_preserved) {
	Alerts::Monitor mon;
	const std::array<int, 3> thresholds{90, 90, 85};

	auto res = mon.evaluate(true, thresholds, make_readings(20, 30, 91, "GPU1"), 5000, true);
	ASSERT_EQ(res.transitions.size(), 1U);
	EXPECT_EQ(res.transitions[0].metric, Alerts::Metric::Gpu);
	EXPECT_EQ(res.transitions[0].detail, "GPU1");
	EXPECT_EQ(mon.get(Alerts::Metric::Gpu).detail, "GPU1");
}

TEST(alerts, config_threshold_validation) {
	for (const char* key : {"alert_cpu_threshold", "alert_mem_threshold", "alert_gpu_threshold"}) {
		EXPECT_TRUE(Config::intValid(key, "0"));
		EXPECT_TRUE(Config::intValid(key, "1"));
		EXPECT_TRUE(Config::intValid(key, "90"));
		EXPECT_TRUE(Config::intValid(key, "100"));

		EXPECT_FALSE(Config::intValid(key, "-1"));
		EXPECT_FALSE(Config::validError.empty());

		EXPECT_FALSE(Config::intValid(key, "101"));
		EXPECT_FALSE(Config::validError.empty());

		EXPECT_FALSE(Config::intValid(key, "abc"));
		EXPECT_FALSE(Config::validError.empty());

		EXPECT_FALSE(Config::intValid(key, ""));
		EXPECT_FALSE(Config::validError.empty());
	}
}

TEST(alerts, coordinator_history_is_bounded_to_20) {
	const bool prev_enabled = Config::getB("alert_enabled");
	const bool prev_bell = Config::getB("alert_bell");
	const int prev_cpu = Config::getI("alert_cpu_threshold");
	const int prev_mem = Config::getI("alert_mem_threshold");
	const int prev_gpu = Config::getI("alert_gpu_threshold");

	Config::set("alert_enabled", true);
	Config::set("alert_bell", false);
	Config::set("alert_cpu_threshold", 80);
	Config::set("alert_mem_threshold", 80);
	Config::set("alert_gpu_threshold", 80);

	for (int i = 0; i < 15; ++i) {
		const uint64_t t_base = static_cast<uint64_t>(i) * 1000ULL;
		(void)Alerts::update(make_readings(90, 10, 10), t_base + 100ULL);
		(void)Alerts::update(make_readings(10, 10, 10), t_base + 200ULL);
	}

	const auto hist = Alerts::history();
	EXPECT_EQ(hist.size(), 20U);
	EXPECT_FALSE(Alerts::any_triggered());
	EXPECT_EQ(Alerts::snapshot(Alerts::Metric::Cpu).state, Alerts::AlertState::Normal);
	EXPECT_EQ(Alerts::all_snapshots()[0].state, Alerts::AlertState::Normal);

	Config::set("alert_enabled", prev_enabled);
	Config::set("alert_bell", prev_bell);
	Config::set("alert_cpu_threshold", prev_cpu);
	Config::set("alert_mem_threshold", prev_mem);
	Config::set("alert_gpu_threshold", prev_gpu);
}

#ifdef BTOP_STANDALONE_TEST
int main() {
	for (const auto& tc : registry()) {
		const int before = g_failures;
		tc.fn();
		std::cout << (g_failures == before ? "[PASS] " : "[FAIL] ") << tc.name << '\n';
	}
	std::cout << "Total failures: " << g_failures << '\n';
	return g_failures == 0 ? 0 : 1;
}
#endif
