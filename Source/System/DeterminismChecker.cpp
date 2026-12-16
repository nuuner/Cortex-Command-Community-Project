#include "DeterminismChecker.h"

#include "ActivityMan.h"
#include "ConsoleMan.h"
#include "LuaMan.h"
#include "MovableMan.h"
#include "SceneMan.h"
#include "TimerMan.h"

#include "Activity.h"
#include "Scene.h"
#include "SLTerrain.h"

#include "RTEError.h"
#include "RTETools.h"
#include "System.h"

#include "allegro.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <optional>
#include <sstream>

using namespace RTE;

DeterminismChecker::Mode DeterminismChecker::s_Mode = Mode::Inactive;
bool DeterminismChecker::s_Diverged = false;
std::string DeterminismChecker::s_TraceFilePath;
std::fstream DeterminismChecker::s_TraceFile;
std::thread::id DeterminismChecker::s_MainThreadID;
bool DeterminismChecker::s_KeepingHistory = false;
std::deque<DeterminismChecker::HistoryUpdate> DeterminismChecker::s_History;

void DeterminismChecker::StartRecording(const std::string& traceFilePath) {
	OpenTraceFile(traceFilePath, std::ios::out | std::ios::trunc);
	s_Mode = Mode::Recording;
}

void DeterminismChecker::StartVerifying(const std::string& traceFilePath) {
	OpenTraceFile(traceFilePath, std::ios::in);
	s_Mode = Mode::Verifying;
}

void DeterminismChecker::OpenTraceFile(const std::string& traceFilePath, std::ios::openmode openMode) {
	s_TraceFilePath = traceFilePath;
	s_TraceFile.open(traceFilePath, openMode);
	if (!s_TraceFile.is_open()) {
		// This happens before there are any managers around to report through, and carrying on without checking anything would look just like a run that passed.
		RTEError::ShowMessageBox("Failed to open the determinism trace file \"" + traceFilePath + "\"!");
		std::exit(EXIT_FAILURE);
	}
	s_MainThreadID = std::this_thread::get_id();
}

void DeterminismChecker::KeepHistory(bool keep) {
	s_KeepingHistory = keep;
	s_History.clear();
	if (keep) {
		s_MainThreadID = std::this_thread::get_id();
	}
}

void DeterminismChecker::StartHistoryUpdate(long long simUpdate) {
	if (!s_KeepingHistory) {
		return;
	}
	if (s_History.size() == c_HistoryUpdates) {
		// Reuse vector storage across updates, including during heavy particle churn.
		auto old = std::move(s_History.front());
		s_History.pop_front();
		old.Checkpoints.clear();
		old.Travel.clear();
		old.Settles.clear();
		old.TravelOverflow = old.SettleOverflow = false;
		s_History.push_back(std::move(old));
	} else {
		s_History.emplace_back();
	}
	s_History.back().SimUpdate = simUpdate;
}

void DeterminismChecker::RecordTravel(int64_t id, uint64_t draws) {
	if (!s_History.empty() && draws) {
		auto& update = s_History.back();
		if (update.Travel.size() < 512) {
			update.Travel.emplace_back(id, draws);
		} else {
			update.TravelOverflow = true;
		}
	}
}

void DeterminismChecker::RecordSettle(int64_t id, int x, int y, int before, int after, int width, int height) {
	if (!s_History.empty() && before != after && after >= 0) {
		auto& update = s_History.back();
		if (update.Settles.size() < 256) {
			// Invert TerrainSync::Measure's rounded-down slice boundaries.
			const int64_t pos = int64_t(y) * width + x;
			const int slice = int(((pos + 1) * 60 - 1) / (int64_t(width) * height));
			update.Settles.push_back({id, x, y, before, after, slice});
		} else {
			update.SettleOverflow = true;
		}
	}
}

bool DeterminismChecker::WriteHistory(std::ostream& output, long long simUpdate, std::string_view linePrefix) {
	auto update = std::find_if(s_History.rbegin(), s_History.rend(), [simUpdate](const HistoryUpdate& historyUpdate) { return historyUpdate.SimUpdate == simUpdate; });
	if (update == s_History.rend()) {
		return false;
	}
	for (const auto& [label, hash]: update->Checkpoints) {
		output << std::format("{}{} {:016x}\n", linePrefix, label, hash);
	}
	output << "Lockstep movement at update " << simUpdate << ":";
	for (const auto& [id, draws]: update->Travel) {
		output << " " << id << "=" << draws;
	}
	output << (update->TravelOverflow ? " truncated\n" : "\n");
	const int slice = (simUpdate + 1) % 60;
	int remaining = 256;
	bool truncated = false;
	for (auto it = update; it != s_History.rend() && it->SimUpdate > simUpdate - 60; ++it) {
		truncated |= it->SettleOverflow;
		for (const auto& change: it->Settles) {
			if (change.slice == slice && remaining-- > 0) {
				output << std::format("Lockstep settle at update {}: object {} ({},{}) {}->{}\n", it->SimUpdate, change.id, change.x, change.y, change.before, change.after);
			}
		}
	}
	if (remaining < 0 || truncated) {
		output << "Lockstep settle history truncated\n";
	}
	return true;
}

void DeterminismChecker::Stop() {
	if (s_Mode == Mode::Inactive) {
		return;
	}

	if (g_SceneMan.GetScene()) {
		CheckpointSimState("End of run", true, true);
	}

	std::string remainingCheckpoint;
	if (s_Mode == Mode::Verifying && !s_Diverged && std::getline(s_TraceFile, remainingCheckpoint)) {
		ReportDivergence(remainingCheckpoint, "Nothing, this run ended before the recorded one did.");
	}

	s_TraceFile.close();
	s_Mode = Mode::Inactive;
}

void DeterminismChecker::SubmitCheckpoint(std::string_view label, uint64_t hash) {
	RTEAssert(std::this_thread::get_id() == s_MainThreadID, "Determinism checkpoints can only be made from the main thread, as there's no telling which order they would get made in otherwise!");

	if (s_KeepingHistory && !s_History.empty()) {
		s_History.back().Checkpoints.emplace_back(label, hash);
	}
	// Without a trace file there's nothing more to do, and the managers this goes by may not be there yet.
	if (s_Mode == Mode::Inactive) {
		return;
	}

	std::string checkpoint = std::format("{} {:016x} {}", g_TimerMan.GetSimUpdateCount(), hash, label);

	if (s_Mode == Mode::Recording) {
		s_TraceFile << checkpoint << "\n";
	} else if (!s_Diverged) {
		std::string expectedCheckpoint;
		if (!std::getline(s_TraceFile, expectedCheckpoint)) {
			ReportDivergence("Nothing, the recorded run ended before this one did.", checkpoint);
		} else if (checkpoint != expectedCheckpoint) {
			ReportDivergence(expectedCheckpoint, checkpoint);
		}
	}
}

void DeterminismChecker::CheckpointSimState(std::string_view label, bool endsUpdate) {
	// The layers, and the items and particles at every step, cost too much to check every update just for the history.
	bool traceFileInUse = s_Mode != Mode::Inactive;
	CheckpointSimState(label, traceFileInUse && g_TimerMan.GetSimUpdateCount() % c_SceneCheckInterval == 0, traceFileInUse || endsUpdate);
}

void DeterminismChecker::CheckpointSimState(std::string_view label, bool checkSceneLayers, bool checkItemsAndParticles) {
	Checkpoint(std::format("{} - RNG", label), g_RandomGenerator.PeekNext());

	Checkpoint(std::format("{} - Master Lua state RNG", label), g_LuaMan.GetMasterScriptState().GetRandomGenerator().PeekNext());
	const LuaStatesArray& luaStates = g_LuaMan.GetThreadedScriptStates();
	for (size_t i = 0; i < luaStates.size(); ++i) {
		Checkpoint(std::format("{} - Lua state {} RNG", label, i), luaStates[i].GetRandomGenerator().PeekNext());
	}
	// What the AI decides isn't in the actors' hash, so an AI that decides differently would show only later, as the sim RNG. One checkpoint for all the states' AI RNGs, since this runs several times every update in lockstep.
	StateHasher aiRandomHasher;
	aiRandomHasher.Add(g_LuaMan.GetMasterScriptState().GetAIRandomGenerator().PeekNext());
	for (const LuaStateWrapper& luaState: luaStates) {
		aiRandomHasher.Add(luaState.GetAIRandomGenerator().PeekNext());
	}
	Checkpoint(std::format("{} - AI RNG", label), aiRandomHasher.GetHash());
	StateHasher controlsHasher;
	g_MovableMan.HashControls(controlsHasher);
	Checkpoint(std::format("{} - Controls", label), controlsHasher.GetHash());

	// For finding what it is that two machines have differently: set CCCP_DETERMINISM_DUMP to the sim update that their traces first differ at, and compare the files that this writes next to each one's trace.
	if (const char* dumpUpdate = std::getenv("CCCP_DETERMINISM_DUMP"); dumpUpdate && s_Mode == Mode::Recording && std::atoll(dumpUpdate) == static_cast<long long>(g_TimerMan.GetSimUpdateCount())) {
		std::ofstream dump(s_TraceFilePath + ".dump", std::ios::app);
		dump << "==== " << label << "\n";
		g_MovableMan.DumpState(dump);
	}

	// Apart, so that a difference that starts outside the actors shows as one.
	StateHasher actorsHasher;
	if (checkItemsAndParticles) {
		StateHasher itemsHasher;
		StateHasher particlesHasher;
		g_MovableMan.HashState(actorsHasher, itemsHasher, particlesHasher);
		Checkpoint(std::format("{} - Actors", label), actorsHasher.GetHash());
		Checkpoint(std::format("{} - Items", label), itemsHasher.GetHash());
		Checkpoint(std::format("{} - Particles", label), particlesHasher.GetHash());
	} else {
		g_MovableMan.HashActors(actorsHasher);
		Checkpoint(std::format("{} - Actors", label), actorsHasher.GetHash());
	}

	if (const Activity* activity = g_ActivityMan.GetActivity()) {
		StateHasher activityHasher;
		activityHasher.Add(activity->GetActivityState());
		for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
			activityHasher.Add(activity->GetTeamFunds(team));
		}
		Checkpoint(std::format("{} - Activity", label), activityHasher.GetHash());
	}

	if (checkSceneLayers) {
		CheckpointSceneLayers(label);
	}
}

void DeterminismChecker::CheckpointSceneLayers(std::string_view label) {
	Scene* scene = g_SceneMan.GetScene();
	if (!scene) {
		return;
	}

	auto hashBitmap = [](BITMAP* bitmap) {
		StateHasher hasher;
		size_t bytesPerLine = static_cast<size_t>(bitmap->w) * (bitmap_color_depth(bitmap) / 8);
		for (int y = 0; y < bitmap->h; ++y) {
			hasher.AddBytes(bitmap->line[y], bytesPerLine);
		}
		return hasher.GetHash();
	};

	Checkpoint(std::format("{} - Terrain material", label), hashBitmap(scene->GetTerrain()->GetMaterialBitmap()));

	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		if (const SceneLayer* unseenLayer = scene->GetUnseenLayer(team)) {
			Checkpoint(std::format("{} - Team {} unseen layer", label, team + 1), hashBitmap(unseenLayer->GetBitmap()));
		}
	}
}

bool DeterminismChecker::CheckHistory() {
	bool allPassed = true;
	auto expect = [&allPassed](const std::string& name, bool passed, const std::string& what) {
		if (!passed) {
			std::cerr << std::format("Determinism history case {}: expected {}.", name, what) << std::endl;
			allPassed = false;
		}
	};
	auto hashOf = [](int value) {
		StateHasher hasher;
		hasher.Add(value);
		return hasher.GetHash();
	};
	auto written = [](long long simUpdate, std::string_view linePrefix) -> std::optional<std::string> {
		std::ostringstream output;
		return WriteHistory(output, simUpdate, linePrefix) ? std::optional(output.str()) : std::nullopt;
	};

	RandomGenerator generator;
	generator.Seed(13);
	const auto next = generator.PeekNext();
	expect("peek", generator.DrawCount() == 0 && generator.PeekNext() == next, "no draws");
	generator.RandomNum<double>();
	generator.RandomNum<float>();
	generator.RandomNum<int>(1, 100);
	expect("raw draw count", generator.DrawCount() == 4, "two draws for a double, one each for a float and an integer");

	KeepHistory(true);
	StartHistoryUpdate(1);
	Checkpoint("a", 1);
	Checkpoint("b", 2);
	StartHistoryUpdate(2);
	Checkpoint("c", 3);
	RecordTravel(42, 3);
	RecordSettle(42, 0, 3, 1, 17, 1, 60);
	RecordSettle(43, 0, 4, 1, 17, 1, 60);
	const auto detail = written(2, "");
	expect("movement and foreground", detail && detail->ends_with("Lockstep movement at update 2: 42=3\nLockstep settle at update 2: object 42 (0,3) 1->17\n"), "draws and only the selected slice");
	expect("keeps an update", written(1, "x ") == std::format("x a {:016x}\nx b {:016x}\nLockstep movement at update 1:\n", hashOf(1), hashOf(2)), "update 1's two checkpoints, in order");
	expect("unknown update", !written(3, ""), "nothing for an update that never started");

	for (long long simUpdate = 3; simUpdate <= 181; ++simUpdate) {
		StartHistoryUpdate(simUpdate);
	}
	expect("drops the oldest", !written(1, "") && written(2, ""), "update 1 dropped and update 2 kept, with 180 updates after update 2");

	KeepHistory(false);
	expect("stops", !IsActive() && !written(2, ""), "nothing kept and nothing checked");
	return allPassed;
}

void DeterminismChecker::ReportDivergence(const std::string& expectedCheckpoint, const std::string& actualCheckpoint) {
	s_Diverged = true;

	// Checkpoints are written out as the sim update they were made in, the hash of the checked values, and the label.
	std::string report = "Determinism break! This run diverged from the one recorded in \"" + s_TraceFilePath + "\".\nExpected: " + expectedCheckpoint + "\nGot:      " + actualCheckpoint;

	g_ConsoleMan.PrintString("ERROR: " + report);
	// The console can't be seen from the outside, so also report it in a way that whatever launched this run can pick up.
	std::cerr << report << std::endl;

	System::SetQuit();
}
