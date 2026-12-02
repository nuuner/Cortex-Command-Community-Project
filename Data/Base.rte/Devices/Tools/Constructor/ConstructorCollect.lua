function Create(self)
	self.speed = self.Vel.Magnitude;
	if self.Sharpness ~= rte.NoMOID then
		local mo = MovableMan:GetMOFromID(self.Sharpness);
		if mo then
			-- Kept by unique ID, since the MO itself would be left pointing at freed memory once the Constructor is gone.
			self.targetID = mo.UniqueID;
			self.Sharpness = 0;
		end
	else
		self.ToDelete = true;
	end
end

function Update(self)
	local target = self.targetID and MovableMan:FindObjectByUniqueID(self.targetID);
	if target and target.ID ~= rte.NoMOID then
		self:NotResting();
		targetPos = IsHDFirearm(target) and ToHDFirearm(target).MuzzlePos or target.Pos;
		local dist = SceneMan:ShortestDistance(self.Pos, targetPos, SceneMan.SceneWrapsX);
		if dist:MagnitudeIsGreaterThan(self.speed) then
			self.Vel = Vector(dist.X, dist.Y):SetMagnitude(self.speed) - (SceneMan.GlobalAcc * TimerMan.DeltaTimeSecs) * self.GlobalAccScalar;
		else
			self.ToDelete = true;
		end
	else
		self.targetID = nil;
		self.PinStrength = 0;
	end

	if self.PinStrength > 0 then
		self.Pos = self.Pos + self.Vel * rte.PxTravelledPerFrame;
	end
end
