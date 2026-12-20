#!/usr/bin/env python3
"""Exercise attachment changes and nested terrain checks during collision callbacks."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    exe = parser.parse_args().exe.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        run = Path(tmp)
        (run / "Data").symlink_to(Path("Data").resolve(), target_is_directory=True)
        mod = run / "Mods/Travel.rte"
        mod.mkdir(parents=True)
        (mod / "Index.ini").write_text("""DataModule
	ModuleName = Travel Test
	SupportedGameVersion = 7.0.0
	AddActivity = GAScripted
		PresetName = Travel Test
		SceneName = Grasslands
		TeamOfPlayer1 = 0
		MinTeamsRequired = 1
		ScriptPath = Travel.rte/Test.lua
		LuaClassName = TravelTest
	AddEffect = MOSRotating
		CopyOf = Base.rte/Gib Metal Grey Small A
		PresetName = Test Body
		ScriptPath = Travel.rte/Hit.lua
		AtomGroup = AtomGroup
			CopyOf = Base.rte/Null AtomGroup
""")
        (mod / "Test.lua").write_text("""local function dropBody(x, adding)
    local y = 0
    while y < SceneMan.SceneHeight and SceneMan:GetTerrMatter(x, y) == 0 do y = y + 1 end
    local body = CreateMOSRotating("Test Body", "Travel.rte")
    -- First contact on the second and final pixel of travel.
    body.Pos = Vector(x, y - 2)
    if adding then body:SetNumberValue("Adding", 1) end
    body.Vel = Vector(0, 2.1 / (20 * TimerMan.DeltaTimeSecs))
    body.GlobalAccScalar = 0
    body.AngularVel = 0
    for i = 1, 2 do
        local part = CreateAttachable("Null Attachable", "Base.rte")
        part.CollidesWithTerrainWhileAttached = true
        body:AddAttachable(part, Vector(0, -i * 10))
    end
    MovableMan:AddParticle(body)
end

function TravelTest:StartActivity()
    dropBody(500, false)
    dropBody(550, true)
    -- Both probes touch the same pixel. Only the inner probe checks against softer sand.
    for y = 0, SceneMan.SceneHeight - 1 do
        local material = SceneMan:GetTerrMatter(600, y)
        if material ~= 0 and SceneMan:GetMaterialFromID(material).Strength > SceneMan:GetMaterialFromID(8).Strength then
            local outer = CreateMOSRotating("Test Body", "Travel.rte")
            outer.Pos = Vector(600, y)
            outer:SetNumberValue("Nested", 1)
            if outer:MoveOutOfTerrain(material) then print("Outer probe clear") end
            DeleteEntity(outer)
            break
        end
    end
end
""")
        (mod / "Hit.lua").write_text("""function OnCollideWithTerrain(self)
    if self.checked then return end
    self.checked = true
    if self:NumberValueExists("Nested") then
        local inner = CreateAttachable("Null Attachable", "Base.rte")
        inner.Pos = self.Pos
        if not inner:MoveOutOfTerrain(8) then print("Inner probe buried") end
        DeleteEntity(inner)
        return
    end
    if self:NumberValueExists("Adding") then
        -- The body is still above ground while its first collision is being processed.
        if self:MoveOutOfTerrain(8) then print("Self probe clear") end
        for i = 3, 10 do
            local part = CreateAttachable("Null Attachable", "Base.rte")
            part.CollidesWithTerrainWhileAttached = true
            self:AddAttachable(part, Vector(0, -i * 10))
        end
        self.added = true
        return
    end
    for part in self.Attachables do
        self:RemoveAttachable(part)
        break
    end
    for part in self.Attachables do
        if part.ParentOffset.Y == -20 then print("Trailing part retained") end
    end
end

function Update(self)
    if not self.added then return end
    self.updates = (self.updates or 0) + 1
    if self.updates == 2 then
        local count = 0
        for part in self.Attachables do count = count + 1 end
        if count == 10 then print("Added parts retained") end
    end
end
""")
        settings = run / "Userdata/Settings.ini"
        settings.parent.mkdir()
        settings.write_text("SettingsMan\n\tDisableCrashDialogs = 1\n\tMuteMaster = 1\n")
        mac = ["-ApplePersistenceIgnoreState", "YES"] if sys.platform == "darwin" else []
        subprocess.run([exe, *mac, "-headless", "-net-no-stats", "-activity", "GAScripted", "Travel Test",
                        "Grasslands", "-sim-updates", "5"], cwd=run, check=True, timeout=60,
                       env=dict(os.environ, CCCP_LOBBY_SERVER="-", CCCP_SETTINGSPATH=str(settings)))
        log = (run / "LogConsole.txt").read_text(errors="replace")
        assert "Atom returning step with positive hit but without ID stored!" not in log, log[-1000:]
        for marker in ("Trailing part retained", "Added parts retained", "Inner probe buried", "Outer probe clear", "Self probe clear"):
            assert marker in log, (marker, log[-1000:])
        print("Terrain attachment and nested collision checks passed.")


if __name__ == "__main__":
    main()
