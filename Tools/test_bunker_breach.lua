-- Run from the repository root with luajit Tools/test_bunker_breach.lua.
Activity = { NOTEAM = -1 }
BunkerBreach = { CPUTeam = 1, attackerTeam = 0, defenderTeam = 1 }
dofile("Data/Base.rte/Activities/BunkerBreach.lua")

function Timer()
	return {
		SetSimTimeLimitMS = function(self, limit) self.limit = limit end,
		GetSimTimeLimitMS = function(self) return self.limit end,
	}
end

local saved = { ["AI.isDefenderTeam"] = 1 }
function BunkerBreach:LoadNumber(key)
	return saved[key] or 0
end
function BunkerBreach:SaveNumber(key, value)
	assert(type(value) == "number", key)
	saved[key] = value
end

for _, budget in ipairs({ 123.5, 0, -5 }) do
	saved["AI.internalReinforcementBudget"] = budget
	BunkerBreach:ResumeLoadedGame()
	local ai = BunkerBreach.AI
	assert(next(ai.internalReinforcementDoorsAndActorsToSpawn) == nil)
	assert((ai.internalReinforcementBudget > 0) == (budget > 0))
	saved = {}
	BunkerBreach:OnSave()
	assert(saved["AI.internalReinforcementBudget"] == budget)
	assert(saved["AI.isDefenderTeam"] == 1 and not saved["AI.majorAttackTimer.ElapsedSimTimeMS"])
end

-- A major attack has its own schedule, independent of the next regular drop.
BunkerBreach.CPUTeam = BunkerBreach.attackerTeam
saved = {
	["AI.isAttackerTeam"] = 1,
	["AI.spawnTimer.ElapsedSimTimeMS"] = 25,
	["AI.spawnTimer.SimTimeLimitMS"] = 5000,
	["AI.majorAttackTimer.ElapsedSimTimeMS"] = 100,
	["AI.majorAttackTimer.SimTimeLimitMS"] = 300000,
	["AI.initialMajorAttackDelay"] = 270000,
	["AI.isLaunchingMajorAttack"] = 1,
}
BunkerBreach:ResumeLoadedGame()
saved = {}
BunkerBreach:OnSave()
BunkerBreach:ResumeLoadedGame()
local ai = BunkerBreach.AI
assert(ai.spawnTimer.ElapsedSimTimeMS == 25 and ai.spawnTimer:GetSimTimeLimitMS() == 5000)
assert(ai.majorAttackTimer.ElapsedSimTimeMS == 100 and ai.majorAttackTimer:GetSimTimeLimitMS() == 300000)
assert(ai.initialMajorAttackDelay == 270000 and ai.isLaunchingMajorAttack and not ai.isDefenderTeam)

BunkerBreach.CPUTeam = Activity.NOTEAM
BunkerBreach:SetupAIVariables()
saved = {}
BunkerBreach:OnSave()
BunkerBreach:ResumeLoadedGame()
assert(not BunkerBreach.AI.isAttackerTeam and not BunkerBreach.AI.isDefenderTeam)
assert(not BunkerBreach.AI.spawnTimer)
BunkerBreach:OnSave()
