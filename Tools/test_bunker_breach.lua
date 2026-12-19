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

-- Repeated targets share a door search only within the current wave.
local first, second = { Pos = 1 }, { Pos = 2 }
local doors = { 1, 2, 3, 4, 5, 6, 7, 8 }
BunkerBreach.AI = { enemyUnitsInsideBunker = { first, second }, internalReinforcementPositions = doors }
local searches = 0
SceneMan = { SceneWidth = 1000, SceneHeight = 1000, Scene = {} }
function SceneMan.Scene:CalculatePath(door, target)
	searches = searches + 1
	return math.abs(door - target) + 1
end
function GetPathFindingFlyingJumpHeight() return 1 end
function GetPathFindingDefaultDigStrength() return 1 end
local random, rolls = math.random, 0
math.random = function()
	rolls = rolls + 1
	return rolls == 2 and 2 or 1
end
local wave = BunkerBreach:CalculateInternalReinforcementPositionsToEnemyTargets(5)
assert(rolls == 5 and #wave[1] == 4 and wave[1][4] == first and wave[2][1] == second)
assert(searches == 2 * #doors)
first.Pos = 8
wave = BunkerBreach:CalculateInternalReinforcementPositionsToEnemyTargets(5)
math.random = random
assert(rolls == 10 and #wave[8] == 5 and searches == 3 * #doors)

-- A bunker without doors must still be able to call a drop.
Actor = { AIMODE_BRAINHUNT = 1, AIMODE_GOLDDIG = 2, AIMODE_SENTRY = 3, AIMODE_GOTO = 4 }
local actors, orders = {}, {}
MovableMan = {
	FindObjectByUniqueID = function(_, id) return actors[id] end,
	IsActor = function(_, actor) return actors[actor.UniqueID] == actor end,
}
function ToActor(actor) return actor end
function SceneMan.Scene:GetArea() return nil end
local function unit(id, mode)
	local actor = { UniqueID = id, Pos = id, AIMode = mode, Team = id > 100 and 0 or 1 }
	function actor:IsInGroup() return false end
	function actor:AddAIMOWaypoint(enemy) table.insert(orders, { self.UniqueID, enemy.UniqueID }) end
	actors[id] = actor
	return actor
end
ai = { isDefenderTeam = true, difficultyRatio = 1, enemyHumanIsRamboing = true, funds = 500,
	internalReinforcementBudget = 500, enemyUnitsInsideBunker = {}, friendlyUnitsInsideBunker = {} }
BunkerBreach.AI = ai
BunkerBreach.CPUTeam = 1
BunkerBreach:SetupDefenderInternalReinforcementAreas()
local drops = 0
function BunkerBreach:CreateDrop() drops = drops + 1 end
function BunkerBreach:CalculateAISpawnDelay() end
math.random = function(low, high) return high or 0.25 end
for i = 1, 20 do ai.enemyUnitsInsideBunker[i] = unit(100 + i) end
for i = 1, 50 do ai.friendlyUnitsInsideBunker[i] = unit(i, Actor.AIMODE_GOLDDIG) end
searches = 0
BunkerBreach:UpdateAISpawns()
assert(drops == 1 and searches == 8)

-- Exercise the normal update loop with a wave that cannot send any guards.
BunkerBreach.winConditionCheckTimer = { IsPastSimTimeLimit = function() return false end }
ai.spawnTimer = { IsPastSimTimeLimit = function() return false end }
BunkerBreach.ActivityState = 1
function BunkerBreach:GetTeamFunds() return 500 end
function BunkerBreach:UpdatePlayerObjectiveArrowsAndScreenText() end
for i = 2, 125 do
	BunkerBreach:UpdateActivity()
	assert(searches == 8 * i)
end
assert(not ai.guardSearch and #orders == 0)

-- A removed target and guard cannot receive orders after a yield. Keep the remaining order.
ai.enemyUnitsInsideBunker = { actors[101], actors[102], actors[103] }
for i = 1, 50 do actors[i].AIMode = Actor.AIMODE_BRAINHUNT end
BunkerBreach:UpdateAISpawns()
actors[101], actors[50] = nil, nil
for i = 1, 15 do BunkerBreach:UpdateActivity() end
assert(not ai.guardSearch and #orders == 2)
assert(orders[1][1] == 49 and orders[1][2] == 102 and orders[2][2] == 103)
math.random = random
