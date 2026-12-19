#!/usr/bin/env python3
"""Exercise a terrain callback that removes the first of two attached collision shapes."""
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
        (mod / "Test.lua").write_text("""function TravelTest:StartActivity()
    local y = 0
    while y < SceneMan.SceneHeight and SceneMan:GetTerrMatter(500, y) == 0 do y = y + 1 end
    local body = CreateMOSRotating("Test Body", "Travel.rte")
    -- First contact on the second and final pixel of travel.
    body.Pos = Vector(500, y - 2)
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
""")
        (mod / "Hit.lua").write_text("""function OnCollideWithTerrain(self)
    if self.dropped then return end
    self.dropped = true
    for part in self.Attachables do
        self:RemoveAttachable(part)
        break
    end
    for part in self.Attachables do
        if part.ParentOffset.Y == -20 then print("Trailing part retained") end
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
        assert "Trailing part retained" in log, log[-1000:]
        print("Terrain callback removed an attachment without stepping the next part twice.")


if __name__ == "__main__":
    main()
