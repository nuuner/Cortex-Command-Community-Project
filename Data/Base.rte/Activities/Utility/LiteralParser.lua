-- Reads back what SaveLoadHandler:SerializeTable writes, without running it as Lua.
-- A saved game, or an object copied from the other machine in a multiplayer game, can hold any text here, so it's parsed and never loaded as code.

-- local LiteralParser = require("Activities/Utility/LiteralParser");
-- LiteralParser.Parse(text) gives the table, or nil and why not.
-- LiteralParser.ParseVector(text) and LiteralParser.ParseBox(text) give a Vector or Box from the strings SerializeTable writes for them, or nil.

local find, sub, match, char, concat = string.find, string.sub, string.match, string.char, table.concat;
local tonumber, type = tonumber, type;
local Vector, Box = Vector, Box;

local maxDepth = 200;
local escapes = {a = "\a", b = "\b", f = "\f", n = "\n", r = "\r", t = "\t", v = "\v", ["\\"] = "\\", ['"'] = '"', ["'"] = "'"};

local function skipSpace(text, position)
	local _, last = find(text, "^%s*", position);
	return last + 1;
end

-- Reads a number as tostring writes it, from position. Gives the number and the position after it, or nil.
local function readNumber(text, position)
	local _, last = find(text, "^%-?%d+", position);
	if not last then
		return nil;
	end
	local start = position;
	position = last + 1;
	_, last = find(text, "^%.%d+", position);
	if last then
		position = last + 1;
	end
	_, last = find(text, "^[eE][%-+]?%d+", position);
	if last then
		position = last + 1;
	end
	return tonumber(sub(text, start, position - 1)), position;
end

local function wholeNumber(text)
	local number, position = readNumber(text, 1);
	if number and position == #text + 1 then
		return number;
	end
	return nil;
end

-- Reads a quoted string with Lua's escapes, from the opening quote. Gives the string and the position after it, or nil.
local function readString(text, position, quote)
	local parts = {};
	position = position + 1;
	while true do
		local stop = find(text, "[\\\n\r" .. quote .. "]", position);
		if not stop then
			return nil;
		end
		parts[#parts + 1] = sub(text, position, stop - 1);
		local character = sub(text, stop, stop);
		if character == quote then
			return concat(parts), stop + 1;
		elseif character ~= "\\" then
			return nil;
		end
		local escaped = sub(text, stop + 1, stop + 1);
		if escapes[escaped] then
			parts[#parts + 1] = escapes[escaped];
			position = stop + 2;
		elseif escaped == "\n" or escaped == "\r" then
			-- A backslash before a line break is a line break, and "\r\n" or "\n\r" counts as one.
			parts[#parts + 1] = "\n";
			position = stop + 2;
			local after = sub(text, position, position);
			if (after == "\n" or after == "\r") and after ~= escaped then
				position = position + 1;
			end
		else
			local digits = match(text, "^%d%d?%d?", stop + 1);
			local code = digits and tonumber(digits);
			if not code or code > 255 then
				return nil;
			end
			parts[#parts + 1] = char(code);
			position = stop + 1 + #digits;
		end
	end
end

local parseTable;

-- Gives the value and the position after it. The value is nil for inf and nan, which loadstring read as undefined globals. The position is nil if there is no value here.
local function parseValue(text, position, depth)
	position = skipSpace(text, position);
	local character = sub(text, position, position);
	if character == "{" then
		return parseTable(text, position, depth + 1);
	elseif character == '"' then
		return readString(text, position, '"');
	elseif character == "-" or find(character, "^%d") then
		return readNumber(text, position);
	end
	local word = match(text, "^[%a_][%w_]*", position);
	if word == "true" then
		return true, position + 4;
	elseif word == "false" then
		return false, position + 5;
	elseif word == "inf" or word == "nan" then
		return nil, position + 3;
	end
	return nil, nil;
end

parseTable = function(text, position, depth)
	if depth > maxDepth then
		return nil, nil;
	end
	local result = {};
	position = position + 1;
	while true do
		position = skipSpace(text, position);
		local character = sub(text, position, position);
		if character == "}" then
			return result, position + 1;
		elseif character ~= "[" then
			return nil, nil;
		end
		position = skipSpace(text, position + 1);
		local key;
		if sub(text, position, position) == "'" then
			key, position = readString(text, position, "'");
		else
			key, position = readNumber(text, position);
		end
		if key == nil then
			return nil, nil;
		end
		position = skipSpace(text, position);
		if sub(text, position, position) ~= "]" then
			return nil, nil;
		end
		position = skipSpace(text, position + 1);
		if sub(text, position, position) ~= "=" then
			return nil, nil;
		end
		local value;
		value, position = parseValue(text, position + 1, depth);
		if not position then
			return nil, nil;
		end
		result[key] = value;
		position = skipSpace(text, position);
		character = sub(text, position, position);
		if character == "," then
			position = position + 1;
		elseif character ~= "}" then
			return nil, nil;
		end
	end
end

local LiteralParser = {};

function LiteralParser.Parse(text)
	if type(text) ~= "string" then
		return nil, "it isn't text";
	end
	local position = skipSpace(text, 1);
	if sub(text, position, position) ~= "{" then
		return nil, "it doesn't start with {";
	end
	local result;
	result, position = parseTable(text, position, 1);
	if not position then
		return nil, "it isn't a saved table";
	end
	if skipSpace(text, position) ~= #text + 1 then
		return nil, "there is more after the table";
	end
	return result;
end

function LiteralParser.ParseVector(text)
	local x, y = match(text, "^Vector%(([^,]*),([^,]*)%)$");
	x, y = x and wholeNumber(x), y and wholeNumber(y);
	if x and y then
		return Vector(x, y);
	end
	return nil;
end

function LiteralParser.ParseBox(text)
	local x1, y1, x2, y2 = match(text, "^Box%(([^,]*),([^,]*),([^,]*),([^,]*)%)$");
	x1, y1, x2, y2 = x1 and wholeNumber(x1), y1 and wholeNumber(y1), x2 and wholeNumber(x2), y2 and wholeNumber(y2);
	if x1 and y1 and x2 and y2 then
		return Box(x1, y1, x2, y2);
	end
	return nil;
end

return LiteralParser;
