#include "Reader.h"
#include "DataModule.h"
#include "DeterminismChecker.h"
#include "Entity.h"
#include "RTETools.h"
#include "ConsoleMan.h"
#include "PresetMan.h"
#include "SettingsMan.h"
#include "System.h"
#include "UntrustedInput.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <sstream>

using namespace RTE;

namespace {
	std::mutex s_ModuleFilesReadMutex;
	std::set<std::string> s_ModuleFilesRead; //!< Every module file a Reader opened, for the lobby to hash what the game loaded.

	// Presets are registered on the parser's thread. A weak reference lets
	// DataModule bind the source even if the last line popped the include.
	thread_local std::unordered_map<std::string, std::weak_ptr<Reader::Source>> s_LoadedSources;

	std::optional<uint64_t> HashStream(std::istream& stream, bool text, std::string* snapshot = nullptr) {
		StateHasher digest;
		char block[16384];
		do {
			stream.read(block, sizeof(block));
			auto end = block + stream.gcount();
			if (snapshot) {
				snapshot->append(block, stream.gcount());
			}
			if (text) {
				end = std::remove(block, end, '\r');
			}
			digest.AddBytes(block, end - block);
		} while (stream);
		if (stream.eof() && !stream.bad()) {
			return digest.GetHash();
		}
		return std::nullopt;
	}

	// Hash and parse the same snapshot. Reopening the path here could identify
	// a replacement file while the parser still reads the original handle.
	std::shared_ptr<Reader::Source> TrackSource(const std::string& path, std::unique_ptr<std::istream>& stream) {
		auto source = std::make_shared<Reader::Source>();
		source->Path = path;
		source->Name = path.substr(path.find('/') + 1);
		source->Text = true;
		std::string bytes;
		source->LoadedHash = HashStream(*stream, true, &bytes);
		stream = std::make_unique<std::istringstream>(std::move(bytes));
		if (!source->LoadedHash) {
			stream->setstate(std::ios::badbit);
		}
		s_LoadedSources[path] = source;
		return source;
	}

	void NoteModuleFileRead(const std::string& filePath) {
		std::lock_guard<std::mutex> lock(s_ModuleFilesReadMutex);
		s_ModuleFilesRead.insert(filePath);
	}
} // namespace

std::shared_ptr<Reader::Source> Reader::Source::Open(const std::string& path, const std::string& name, bool text) {
	auto source = std::make_shared<Source>();
	source->Path = path;
	source->Name = name;
	source->Text = text;
	source->LoadedHash = source->Hash();
	return source;
}

std::optional<uint64_t> Reader::Source::Hash() const {
	try {
		if (!std::filesystem::is_regular_file(Path)) {
			return std::nullopt;
		}
		std::ifstream stream(Path, std::ios::binary);
		if (!stream) {
			return std::nullopt;
		}
		return HashStream(stream, Text);
	} catch (const std::exception&) {
		// An unreadable source has no identity.
	}
	return std::nullopt;
}

std::shared_ptr<const Reader::Source> Reader::LoadedSource(const std::string& path) {
	auto it = s_LoadedSources.find(path);
	return it == s_LoadedSources.end() ? nullptr : it->second.lock();
}

void Reader::NotePresetDependency(const Entity& preset) {
	if (!m_Source) {
		return;
	}
	if (preset.GetModuleID() < 0) {
		m_Source->LoadedHash.reset();
		return;
	}
	const auto* module = g_PresetMan.GetDataModule(preset.GetModuleID());
	if (module && module->IsUserdata()) {
		auto dependency = module->GetSource(preset);
		if (dependency != m_Source) {
			m_Source->Dependencies.push_back(dependency);
		}
	}
}

std::set<std::string> Reader::GetModuleFilesRead() {
	std::lock_guard<std::mutex> lock(s_ModuleFilesReadMutex);
	return s_ModuleFilesRead;
}

void Reader::Clear() {
	m_Source.reset();
	m_Stream = nullptr;
	m_FilePath.clear();
	m_CurrentLine = 1;
	m_PreviousIndent = 0;
	m_IndentDifference = 0;
	m_ObjectEndings = 0;
	m_EndOfStreams = false;
	m_ReportProgress = nullptr;
	m_ReportTabs = "\t";
	m_FileName.clear();
	m_DataModuleName.clear();
	m_DataModuleID = -1;
	m_OverwriteExisting = false;
	m_SkipIncludes = false;
	m_CanFail = false;
	m_NonModulePath = false;
}

Reader::Reader(const std::string& fileName, bool overwrites, const ProgressCallback& progressCallback, bool failOK, bool nonModulePath) {
	Clear();
	m_NonModulePath = nonModulePath;
	Create(fileName, overwrites, progressCallback, failOK);
}

Reader::Reader(std::unique_ptr<std::istream>&& stream, const std::string& fileName, bool overwrites, const ProgressCallback& progressCallback, bool failOK) {
	Clear();
	Create(std::move(stream), fileName, overwrites, progressCallback, failOK);
}

int Reader::Create(const std::string& fileName, bool overwrites, const ProgressCallback& progressCallback, bool failOK) {
	if (fileName.empty()) {
		return -1;
	}
	
	if (m_NonModulePath) {
		m_FilePath = std::filesystem::path(fileName).generic_string();
		// Associate non-module paths with Base to prevent implosions when dealing with creating Entities.
		m_DataModuleName = "Base.rte";
		m_DataModuleID = 0;
	} else {
		m_FilePath = g_PresetMan.GetFullModulePath(fileName);

		// Extract the file name and module name from the path
		m_FileName = m_FilePath.substr(m_FilePath.find_last_of("/\\") + 1);
		m_DataModuleName = g_PresetMan.GetModuleNameFromPath(m_FilePath);
		m_DataModuleID = g_PresetMan.GetModuleID(m_DataModuleName);
	}
	
	const bool track = !m_NonModulePath && m_DataModuleName == c_UserScenesModuleName;
	std::unique_ptr<std::istream> stream = std::make_unique<std::ifstream>(m_FilePath, track ? std::ios::binary : std::ios::in);
	m_Source = track && *stream ? TrackSource(m_FilePath, stream) : nullptr;
	int result = Create(std::move(stream), fileName, overwrites, progressCallback, failOK);
	if (result == 0 && !m_NonModulePath) {
		NoteModuleFileRead(m_FilePath);
	}
	return result;
}

int Reader::Create(std::unique_ptr<std::istream>&& stream, const std::string& fileName, bool overwrites, const ProgressCallback& progressCallback, bool failOK) {
	// We redundantly do this following block of code in both constructors, which feels really ugly and lazy
	if (fileName.empty()) {
		return -1;
	}

	if (m_NonModulePath) {
		m_FilePath = std::filesystem::path(fileName).generic_string();
		// Associate non-module paths with Base to prevent implosions when dealing with creating Entities.
		m_DataModuleName = "Base.rte";
		m_DataModuleID = 0;
	} else {
		m_FilePath = g_PresetMan.GetFullModulePath(fileName);

		// Extract the file name and module name from the path
		m_FileName = m_FilePath.substr(m_FilePath.find_last_of("/\\") + 1);
		m_DataModuleName = g_PresetMan.GetModuleNameFromPath(m_FilePath);
		m_DataModuleID = g_PresetMan.GetModuleID(m_DataModuleName);
	}

	m_CanFail = failOK;

	m_Stream = std::move(stream);

	if (!m_CanFail) {
		RTEAssert(m_Stream->good(), "Failed to open data file \"" + m_FilePath + "\"!");
	}

	m_OverwriteExisting = overwrites;

	// Report that we're starting a new file
	m_ReportProgress = progressCallback;
	if (m_ReportProgress && m_Stream->good()) {
		m_ReportProgress("\t" + m_FileName + " on line " + std::to_string(m_CurrentLine), true);
	}

	return m_Stream->good() ? 0 : -1;
}

int Reader::GetReadModuleID() const {
	return (m_DataModuleID < 0) ? g_PresetMan.GetModuleID(m_DataModuleName) : m_DataModuleID;
}

std::string Reader::WholeFileAsString() const {
	std::stringstream stringStream;
	stringStream << m_Stream->rdbuf();
	return stringStream.str();
}

std::string Reader::ReadLine() {
	DiscardEmptySpace();

	std::string retString;
	char temp;
	char peek = static_cast<char>(m_Stream->peek());

	while (peek != '\n' && peek != '\r' && peek != '\t') {
		temp = static_cast<char>(m_Stream->get());

		// Check for line comment "//"
		if (peek == '/' && m_Stream->peek() == '/') {
			m_Stream->unget();
			break;
		}

		if (m_Stream->eof()) {
			break;
		}
		if (!m_Stream->good()) {
			ReportError("Stream failed for some reason");
		}

		retString.append(1, temp);
		peek = static_cast<char>(m_Stream->peek());
	}
	return TrimString(retString);
}

std::string Reader::ReadPropName() {
	DiscardEmptySpace();

	std::string retString;
	char temp;
	char peek;

	while (true) {
		peek = static_cast<char>(m_Stream->peek());
		if (peek == '=') {
			m_Stream->ignore(1);
			break;
		}
		if (peek == '\n' || peek == '\r' || peek == '\t') {
			ReportError("Property name wasn't followed by a value");
		}

		temp = static_cast<char>(m_Stream->get());
		if (m_Stream->eof()) {
			EndIncludeFile();
			break;
		}
		if (!m_Stream->good() || temp == -1) {
			ReportError("Stream failed for some reason");
			EndIncludeFile();
			break;
		}
		retString.append(1, temp);
	}
	// Trim the string of whitespace
	retString = TrimString(retString);

	// If the property name turns out to be the special IncludeFile,and we're not skipping include files then open that file and read the first property from it instead.
	if (retString == "IncludeFile") {
		if (m_Strict) {
			ReportError("IncludeFile isn't taken from the other machine");
			ReadPropValue();
			DiscardEmptySpace();
			retString = ReadPropName();
		} else if (m_SkipIncludes) {
			// Discard IncludeFile value
			std::string val = ReadPropValue();
			DiscardEmptySpace();
			retString = ReadPropName();
		} else {
			StartIncludeFile();
			// Return the first property name in the new file, this is to make the file inclusion seamless.
			// Alternatively, if StartIncludeFile failed, this will just grab the next prop name and ignore the failed IncludeFile property.
			retString = ReadPropName();
		}
	}
	return retString;
}

std::string Reader::ReadPropValue() {
	std::string fullLine = ReadLine();
	size_t valuePos = fullLine.find_first_of('=');
	std::string propValue = (valuePos == std::string::npos) ? fullLine : fullLine.substr(valuePos + 1);
	return TrimString(propValue);
}

bool Reader::NextProperty() {
	if (!DiscardEmptySpace() || m_EndOfStreams) {
		return false;
	}
	// If there are fewer tabs on the last line eaten this time, that means there are no more properties to read on this object.
	if (m_ObjectEndings < -m_IndentDifference) {
		m_ObjectEndings++;
		return false;
	}
	m_ObjectEndings = 0;
	return true;
}

std::string Reader::TrimString(const std::string& stringToTrim) const {
	if (stringToTrim.empty()) {
		return "";
	}
	size_t start = stringToTrim.find_first_not_of(' ');
	size_t end = stringToTrim.find_last_not_of(' ');

	return stringToTrim.substr(start, (end - start + 1));
}

bool Reader::DiscardEmptySpace() {
	char peek;
	int indent = 0;
	int leadingSpaceCount = 0;
	bool discardedLine = false;

	while (true) {
		peek = static_cast<char>(m_Stream->peek());

		// If we have hit the end and don't have any files to resume, then quit and indicate that
		if (m_Stream->eof()) {
			return EndIncludeFile();
		}
		// Not end-of-file but still got junk back... something went to shit
		if (peek == -1) {
			ReportError("Something went wrong reading the line; make sure it is providing the expected type");
		}

		// Discard spaces
		if (peek == ' ') {
			leadingSpaceCount++;
			m_Stream->ignore(1);
			// Discard tabs, and count them
		} else if (peek == '\t') {
			indent++;
			m_Stream->ignore(1);
			// Discard newlines and reset the tab count for the new line, also count the lines
		} else if (peek == '\n' || peek == '\r') {
			// So we don't count lines twice when there are both newline and carriage return at the end of lines
			if (peek == '\n') {
				m_CurrentLine++;
				// Only report every few lines
				if (m_ReportProgress && (m_CurrentLine % g_SettingsMan.LoadingScreenProgressReportPrecision() == 0)) {
					m_ReportProgress(m_ReportTabs + m_FileName + " reading line " + std::to_string(m_CurrentLine), false);
				}
			}
			indent = 0;
			leadingSpaceCount = 0;
			discardedLine = true;
			m_Stream->ignore(1);

			// Comment line?
		} else if (m_Stream->peek() == '/') {
			char temp = static_cast<char>(m_Stream->get());

			// Confirm that it's a comment line, if so discard it and continue
			if (m_Stream->peek() == '/') {
				while (m_Stream->peek() != '\n' && m_Stream->peek() != '\r' && !m_Stream->eof()) {
					m_Stream->ignore(1);
				}
				// Block comment
			} else if (m_Stream->peek() == '*') {
				int openBlockComments = 1;
				m_BlockCommentOpenTagLines.emplace(m_CurrentLine);

				char temp2 = 0;
				while (openBlockComments > 0 && !m_Stream->eof()) {
					temp2 = static_cast<char>(m_Stream->get());
					if (temp2 == '\n') {
						++m_CurrentLine;
					}

					// Find the matching close tag.
					if (!(temp2 == '*' && m_Stream->peek() == '/')) {
						// Check if a nested block comment open tag.
						if (temp2 == '/' && m_Stream->peek() == '*') {
							openBlockComments++;
							m_BlockCommentOpenTagLines.emplace(m_CurrentLine);
						}
					} else {
						openBlockComments--;
						m_BlockCommentOpenTagLines.pop();
					}
				}
				// Discard that final '/'.
				if (!m_Stream->eof()) {
					m_Stream->ignore(1);
				} else if (openBlockComments > 0) {
					ReportError("File stream ended with an open block comment!\nCouldn't find closing tag for block comment opened on line " + std::to_string(m_BlockCommentOpenTagLines.top()) + ".\n");
				}

				// Not a comment, so it's data, so quit.
			} else {
				m_Stream->putback(temp);
				break;
			}
		} else {
			break;
		}
	}

	// This precaution enables us to use DiscardEmptySpace repeatedly without messing up the indentation tracking logic
	if (discardedLine) {
		if (leadingSpaceCount > 0) {
			ReportError("Encountered space characters used for indentation where a tab character was expected!\nPlease make sure the preset definition structure is correct.\n");
		}
		// Get indentation difference from the last line of the last call to DiscardEmptySpace(), and the last line of this call to DiscardEmptySpace().
		m_IndentDifference = indent - m_PreviousIndent;
		if (m_IndentDifference > 1) {
			ReportError("Over indentation detected!\nPlease make sure the preset definition structure is correct.\n");
		}
		// Save the last tab count
		m_PreviousIndent = indent;
	}
	return true;
}

void Reader::ReportError(const std::string& errorDesc) const {
	// What the other machine sent can be anything, so an error there fails the read instead of the game.
	if (m_Strict) {
		if (m_Failure.empty()) {
			m_Failure = errorDesc + " (line " + std::to_string(m_CurrentLine) + ")";
		}
		return;
	}
	if (m_Source) {
		m_Source->LoadedHash.reset();
	}
	if (!m_CanFail) {
		RTEAbort(errorDesc + "\nError happened in " + m_FilePath + " at line " + std::to_string(m_CurrentLine) + "!");
	} else {
		if (m_ReportProgress) {
			m_ReportProgress(errorDesc + ", skipping!", true);
		}
	}
}

void Reader::CheckStrictNumber() {
	if (m_Strict && m_Stream->fail()) {
		ReportError("A number didn't read as one");
	}
}

bool Reader::CheckStrictNumber(double value, double limit) {
	if (!m_Strict) {
		return true;
	}
	CheckStrictNumber();
	if (!std::isfinite(value) || std::abs(value) > limit) {
		ReportError("The number " + std::to_string(value) + " is out of bounds");
		return false;
	}
	return !m_Stream->fail();
}

bool Reader::CheckPath(const std::string& path, std::string_view requiredExtension) {
	if (m_Source) {
		auto full = g_PresetMan.GetFullModulePath(path);
		const auto extension = std::filesystem::path(full).extension().string();
		if (StringsEqualCaseInsensitive(extension, ".png") || StringsEqualCaseInsensitive(extension, ".bmp")) {
			const auto id = g_PresetMan.GetModuleIDFromPath(full);
			if (id < 0 || g_PresetMan.GetDataModule(id)->IsUserdata()) {
				const auto name = full.substr(full.find('/') + 1);
				m_Source->Dependencies.push_back(Source::Open(full, name, false));
			}
		}
	}
	if (m_Strict && !UntrustedInput::IsSafeModulePath(path, requiredExtension)) {
		ReportError("The path \"" + path.substr(0, 128) + "\" isn't a " + (requiredExtension.empty() ? "file" : std::string(requiredExtension)) + " inside a loaded module");
		return false;
	}
	return true;
}

bool Reader::CheckLuaName(const std::string& name) {
	if (m_Strict && !UntrustedInput::IsPlainLuaIdentifier(name)) {
		ReportError("\"" + name.substr(0, 64) + "\" isn't a Lua name");
		return false;
	}
	return true;
}

bool Reader::CheckRange(long long value, long long min, long long end, std::string_view what) {
	if (m_Strict && (value < min || value >= end)) {
		ReportError("The " + std::string(what) + " " + std::to_string(value) + " is out of range");
		return false;
	}
	return true;
}

bool Reader::StartIncludeFile() {
	// Report that we're including a file
	if (m_ReportProgress) {
		m_ReportProgress(m_ReportTabs + m_FileName + " on line " + std::to_string(m_CurrentLine) + " includes:", false);
	}

	// Get the file path from the current stream before pushing it into the StreamStack, otherwise we can't open a new stream after releasing it because we can't read.
	std::string includeFilePath = g_PresetMan.GetFullModulePath(ReadPropValue());

	// Push the current stream onto the StreamStack for future retrieval when the new include file has run out of data.
	m_StreamStack.push(StreamInfo(m_Stream.release(), m_FilePath, m_CurrentLine, m_PreviousIndent));

	m_FilePath = includeFilePath;
	m_Stream = std::make_unique<std::ifstream>(m_FilePath, m_Source ? std::ios::binary : std::ios::in);
	auto child = m_Source && *m_Stream ? TrackSource(m_FilePath, m_Stream) : nullptr;

	if (m_Stream->fail() || !System::PathExistsCaseSensitive(includeFilePath)) {
		// Backpedal and set up to read the next property in the old stream
		m_Stream.reset(m_StreamStack.top().Stream); // Destructs the current m_Stream and takes back ownership and management of the raw StreamInfo std::istream pointer.
		m_FilePath = m_StreamStack.top().FilePath;
		m_CurrentLine = m_StreamStack.top().CurrentLine;
		m_PreviousIndent = m_StreamStack.top().PreviousIndent;
		m_StreamStack.pop();

		ReportError((!m_CanFail ? "" : m_ReportTabs + "\t") + "Failed to open included data file \"" + includeFilePath + "\"");

		DiscardEmptySpace();
		return false;
	}

	NoteModuleFileRead(m_FilePath);
	m_SourceStack.push(m_Source);
	if (m_Source) {
		m_Source->Dependencies.push_back(child);
		m_Source = std::move(child);
	}

	// Line counting starts with 1, not 0
	m_CurrentLine = 1;
	// This is set to 0, because locally in the included file, all properties start at that count
	m_PreviousIndent = 0;

	m_FileName = m_FilePath.substr(m_FilePath.find_first_of("/\\") + 1);

	// Report that we're starting a new file
	if (m_ReportProgress) {
		m_ReportTabs = "\t";
		for (int i = 0; i < m_StreamStack.size(); ++i) {
			m_ReportTabs.append("\t");
		}
		m_ReportProgress(m_ReportTabs + m_FileName + " on line " + std::to_string(m_CurrentLine), true);
	}
	DiscardEmptySpace();
	return true;
}

bool Reader::EndIncludeFile() {
	if (m_ReportProgress) {
		m_ReportProgress(m_ReportTabs + m_FileName + " - done! " + static_cast<char>(-42), false);
	}

	if (m_StreamStack.empty()) {
		m_EndOfStreams = true;
		return false;
	}

	m_Source = m_SourceStack.top();
	m_SourceStack.pop();
	// Replace the current included stream with the parent one
	m_Stream.reset(m_StreamStack.top().Stream);
	m_FilePath = m_StreamStack.top().FilePath;
	m_CurrentLine = m_StreamStack.top().CurrentLine;

	// Observe it's being added, not just replaced. This is to keep proper track when exiting out of a file.
	m_PreviousIndent += m_StreamStack.top().PreviousIndent;

	m_StreamStack.pop();

	m_FileName = m_FilePath.substr(m_FilePath.find_first_of("/\\") + 1);

	// Report that we're going back a file
	if (m_ReportProgress) {
		m_ReportTabs = "\t";
		for (int i = 0; i < m_StreamStack.size(); ++i) {
			m_ReportTabs.append("\t");
		}
		m_ReportProgress(m_ReportTabs + m_FileName + " on line " + std::to_string(m_CurrentLine), true);
	}
	DiscardEmptySpace();
	return true;
}
