// The parts of FMOD that the game uses, played through Web Audio (see audio.js).
// Scripts can play sounds from other threads, so all state lives here and only System::update, on the main thread, talks to the browser.
// shortcut: priorities and the 128 voice limit are ignored, add them if busy battles overload the browser's mixer.
#include "fmod/fmod.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
int webAudioReady();
void webAudioStart(int id, const char* path, int bus, int loop, double rate, double gain, double pan, double cutoff, double offset, double length);
void webAudioSet(int id, int loop, double rate, double gain, double pan, double cutoff);
void webAudioStop(int id);
void webAudioBus(int bus, double gain, double cutoff);
}

namespace {
	constexpr int c_SampleRate = 48000;
	constexpr float c_OpenCutoff = 22000.0F;

	struct Dsp {
		std::map<int, float> parameters;
	};

	struct Sound {
		std::string path;
		double length; // In seconds, like every time in here.
		FMOD_MODE mode;
		int loops = 0;
		float minDistance = 1.0F;
		float maxDistance = 10000.0F;
	};

	struct Mix {
		int loop;
		double rate, gain, pan, cutoff;
		bool operator==(const Mix&) const = default;
	};

	// FMOD's handles have no data of their own, so pointers to these are passed around as them.
	struct Control {
		bool isGroup = false;
		float volume = 1.0F;
		float pitch = 1.0F;
		bool muted = false;
		bool paused = false;
		void* userData = nullptr;
		std::vector<Dsp*> dsps;

		float Gain() const { return muted ? 0.0F : volume; }
		float Cutoff() const {
			if (dsps.empty()) {
				return c_OpenCutoff;
			}
			auto cutoff = dsps[0]->parameters.find(1);
			return cutoff == dsps[0]->parameters.end() ? c_OpenCutoff : cutoff->second;
		}
	};

	struct Channel;
	struct Group : Control {
		int bus = 0;
		std::vector<Channel*> channels;
		std::pair<float, float> sent = {-1.0F, -1.0F};
	};

	struct Channel : Control {
		int index = 0;
		int voice = 0;
		bool active = false;
		bool started = false;
		bool fresh = true;
		Sound* sound = nullptr;
		Group* group = nullptr;
		int loops = 0;
		FMOD_VECTOR position3D = {};
		float pan = 0.0F;
		float level3D = 1.0F;
		float minDistance = 1.0F;
		float maxDistance = 10000.0F;
		double position = 0.0;
		std::vector<std::pair<unsigned long long, float>> fadePoints;
		FMOD_CHANNELCONTROL_CALLBACK callback = nullptr;
		Mix sent = {};
	};

	std::mutex s_Guard;
	std::vector<Channel> s_Channels;
	std::array<Group, 4> s_Groups; // Master, then in the order the game makes them: SFX, UI, music. The buses in audio.js match.
	int s_GroupCount = 1;
	int s_NextIndex = 0;
	int s_NextVoice = 0;
	std::vector<FMOD_VECTOR> s_Listeners(1);

	double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	unsigned long long Clock() { return static_cast<unsigned long long>(Now() * c_SampleRate); }

	float Fade(const Channel& channel) {
		const auto& points = channel.fadePoints;
		const unsigned long long now = Clock();
		if (points.empty() || now <= points.front().first) {
			return 1.0F;
		}
		for (size_t i = 1; i < points.size(); ++i) {
			if (now < points[i].first) {
				const auto& [from, start] = points[i - 1];
				const float progress = static_cast<float>(now - from) / static_cast<float>(points[i].first - from);
				return start + (points[i].second - start) * progress;
			}
		}
		return points.back().second;
	}

	Mix GetMix(const Channel& channel) {
		double gain = channel.Gain() * Fade(channel);
		double pan = channel.pan;
		if (!(channel.sound->mode & FMOD_2D)) {
			// The game works out distance attenuation itself, except when panning is at full strength.
			const FMOD_VECTOR* nearest = &s_Listeners[0];
			auto distanceTo = [&channel](const FMOD_VECTOR& listener) { return std::hypot(channel.position3D.x - listener.x, channel.position3D.y - listener.y, channel.position3D.z - listener.z); };
			for (const FMOD_VECTOR& listener: s_Listeners) {
				if (distanceTo(listener) < distanceTo(*nearest)) {
					nearest = &listener;
				}
			}
			const double distance = std::max(distanceTo(*nearest), 1.0F);
			pan += (channel.position3D.x - nearest->x) / distance * channel.level3D;
			if ((channel.sound->mode & FMOD_3D_INVERSEROLLOFF) && distance > channel.minDistance) {
				gain *= 1.0 + (channel.minDistance / distance - 1.0) * channel.level3D;
			}
		}
		return {channel.loops != 0, static_cast<double>(channel.pitch * channel.group->pitch * s_Groups[0].pitch), gain, std::clamp(pan, -1.0, 1.0), channel.Cutoff()};
	}

	bool IsPaused(const Channel& channel) { return channel.paused || channel.group->paused || s_Groups[0].paused; }

	// The callback calls back into here and takes the game's own locks, so it must run without ours.
	void End(Channel& channel, int voice) {
		FMOD_CHANNELCONTROL_CALLBACK callback;
		{
			std::scoped_lock lock(s_Guard);
			if (!channel.active || channel.voice != voice) {
				return;
			}
			callback = channel.callback;
			channel.callback = nullptr;
		}
		if (callback) {
			callback(reinterpret_cast<FMOD_CHANNELCONTROL*>(&channel), FMOD_CHANNELCONTROL_CHANNEL, FMOD_CHANNELCONTROL_CALLBACK_END, nullptr, nullptr);
		}
		std::scoped_lock lock(s_Guard);
		if (channel.active && channel.voice == voice) {
			channel.active = false;
			std::erase(channel.group->channels, &channel);
		}
	}

	std::vector<int> s_VoicesToStop; // Browser voices of channels that were stopped, for the next update.

	void Stop(Channel& channel) {
		int voice;
		{
			std::scoped_lock lock(s_Guard);
			voice = channel.voice;
			if (channel.active && channel.started) {
				s_VoicesToStop.push_back(voice);
				channel.started = false;
			}
		}
		End(channel, voice);
	}

	void StopAll(const std::vector<Channel*>& channels) {
		for (Channel* channel: channels) {
			Stop(*channel);
		}
	}

	Control& Get(FMOD::ChannelControl* control) { return *reinterpret_cast<Control*>(control); }
	Channel& GetChannel(FMOD::ChannelControl* control) { return *reinterpret_cast<Channel*>(control); }
	Group& GetGroup(FMOD::ChannelGroup* group) { return *reinterpret_cast<Group*>(group); }
	Sound& GetSound(FMOD::Sound* sound) { return *reinterpret_cast<Sound*>(sound); }
} // namespace

#define LOCKED(statement) \
	std::scoped_lock lock(s_Guard); \
	statement; \
	return FMOD_OK

extern "C" FMOD_RESULT F_API FMOD_System_Create(FMOD_SYSTEM** system, unsigned int) {
	static char s_System;
	*system = reinterpret_cast<FMOD_SYSTEM*>(&s_System);
	return FMOD_OK;
}

namespace FMOD {
	FMOD_RESULT System::release() { return FMOD_OK; }
	FMOD_RESULT System::setOutput(FMOD_OUTPUTTYPE) { return FMOD_OK; }
	FMOD_RESULT System::setSoftwareChannels(int) { return FMOD_OK; }
	FMOD_RESULT System::getSoftwareChannels(int* count) { *count = 128; return FMOD_OK; }
	FMOD_RESULT System::getSoftwareFormat(int* rate, FMOD_SPEAKERMODE*, int*) { *rate = c_SampleRate; return FMOD_OK; }
	FMOD_RESULT System::setAdvancedSettings(FMOD_ADVANCEDSETTINGS*) { return FMOD_OK; }
	FMOD_RESULT System::getAdvancedSettings(FMOD_ADVANCEDSETTINGS*) { return FMOD_OK; }
	FMOD_RESULT System::set3DSettings(float, float, float) { return FMOD_OK; }

	FMOD_RESULT System::init(int maxChannels, FMOD_INITFLAGS, void*) {
		s_Channels = std::vector<::Channel>(maxChannels);
		for (int i = 0; i < maxChannels; ++i) {
			s_Channels[i].index = i;
		}
		for (int i = 0; i < static_cast<int>(s_Groups.size()); ++i) {
			s_Groups[i].isGroup = true;
			s_Groups[i].bus = i;
		}
		return FMOD_OK;
	}

	FMOD_RESULT System::update() {
		static double s_LastUpdate = Now();
		const double now = Now();
		// The browser stops the game while its tab is hidden, along with the sound.
		const double elapsed = std::min(now - s_LastUpdate, 0.1);
		s_LastUpdate = now;
		const bool ready = webAudioReady();

		std::vector<std::pair<::Channel*, int>> ended;
		{
			std::scoped_lock lock(s_Guard);
			for (int voice: s_VoicesToStop) {
				webAudioStop(voice);
			}
			s_VoicesToStop.clear();

			for (::Channel& channel: s_Channels) {
				if (!channel.active) {
					continue;
				}
				// The browser discards its voices during an interruption. Keep advancing game time
				// so expired effects stay silent and ongoing sounds resume at the right offset.
				if (!ready) {
					channel.started = false;
				}
				const Mix mix = GetMix(channel);
				const bool paused = IsPaused(channel);
				if (!paused && !channel.fresh) {
					channel.position += elapsed * mix.rate;
				}
				channel.fresh = false;
				const double length = channel.sound->length;
				if (channel.loops >= 0 && channel.position >= length * (channel.loops + 1)) {
					if (channel.started && (channel.sound->loops != 0 || length > 20.0)) {
						webAudioStop(channel.voice);
					}
					ended.emplace_back(&channel, channel.voice);
					continue;
				}
				if (channel.started && paused) {
					webAudioStop(channel.voice);
					channel.started = false;
				} else if (!channel.started && !paused && ready && mix.gain > 0.0) {
					webAudioStart(channel.voice, channel.sound->path.c_str(), channel.group->bus, mix.loop, mix.rate, mix.gain, mix.pan, mix.cutoff, std::fmod(channel.position, length), length);
					channel.started = true;
				} else if (channel.started && mix != channel.sent) {
					webAudioSet(channel.voice, mix.loop, mix.rate, mix.gain, mix.pan, mix.cutoff);
				}
				channel.sent = mix;
			}
			for (Group& group: s_Groups) {
				if (!ready) {
					group.sent = {-1.0F, -1.0F}; // A replacement mixer needs our volume and filter settings.
					continue;
				}
				if (const std::pair<float, float> mix = {group.Gain(), group.bus == 3 ? group.Cutoff() : c_OpenCutoff}; mix != group.sent) {
					webAudioBus(group.bus, mix.first, mix.second);
					group.sent = mix;
				}
			}
		}
		for (auto [channel, voice]: ended) {
			End(*channel, voice);
		}
		return FMOD_OK;
	}

	FMOD_RESULT System::set3DNumListeners(int count) { LOCKED(s_Listeners.resize(std::max(count, 1))); }
	FMOD_RESULT System::set3DListenerAttributes(int listener, const FMOD_VECTOR* position, const FMOD_VECTOR*, const FMOD_VECTOR*, const FMOD_VECTOR*) {
		std::scoped_lock lock(s_Guard);
		if (listener < 0 || listener >= static_cast<int>(s_Listeners.size())) {
			return FMOD_ERR_INVALID_PARAM;
		}
		s_Listeners[listener] = *position;
		return FMOD_OK;
	}

	FMOD_RESULT System::getChannelsPlaying(int* channels, int* realChannels) {
		std::scoped_lock lock(s_Guard);
		*channels = std::count_if(s_Channels.begin(), s_Channels.end(), [](const ::Channel& channel) { return channel.active; });
		if (realChannels) {
			*realChannels = std::count_if(s_Channels.begin(), s_Channels.end(), [](const ::Channel& channel) { return channel.active && channel.started; });
		}
		return FMOD_OK;
	}

	FMOD_RESULT System::createSound(const char* path, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO*, Sound** sound) {
		// The build packs each sound as a text file with its length. The browser fetches the real one when it's first played.
		std::ifstream file(path);
		double milliseconds;
		if (!(file >> milliseconds)) {
			return FMOD_ERR_FILE_NOTFOUND;
		}
		*sound = reinterpret_cast<Sound*>(new ::Sound{path, std::max(milliseconds, 1.0) / 1000.0, mode});
		return FMOD_OK;
	}

	FMOD_RESULT System::createDSPByType(FMOD_DSP_TYPE, DSP** dsp) { *dsp = reinterpret_cast<DSP*>(new Dsp); return FMOD_OK; }

	FMOD_RESULT System::createChannelGroup(const char*, ChannelGroup** group) {
		if (s_GroupCount == static_cast<int>(s_Groups.size())) {
			return FMOD_ERR_MEMORY;
		}
		*group = reinterpret_cast<ChannelGroup*>(&s_Groups[s_GroupCount++]);
		return FMOD_OK;
	}
	FMOD_RESULT System::getMasterChannelGroup(ChannelGroup** group) { *group = reinterpret_cast<ChannelGroup*>(&s_Groups[0]); return FMOD_OK; }

	FMOD_RESULT System::playSound(Sound* sound, ChannelGroup* group, bool paused, Channel** channel) {
		if (!sound) {
			return FMOD_ERR_INVALID_PARAM;
		}
		std::scoped_lock lock(s_Guard);
		for (size_t tried = 0; tried < s_Channels.size(); ++tried) {
			::Channel& candidate = s_Channels[s_NextIndex];
			s_NextIndex = (s_NextIndex + 1) % static_cast<int>(s_Channels.size());
			if (candidate.active) {
				continue;
			}
			const int index = candidate.index;
			candidate = ::Channel();
			candidate.index = index;
			candidate.voice = ++s_NextVoice;
			candidate.active = true;
			candidate.paused = paused;
			candidate.sound = &GetSound(sound);
			candidate.group = group ? &GetGroup(group) : &s_Groups[0];
			candidate.loops = (candidate.sound->mode & FMOD_LOOP_NORMAL) ? candidate.sound->loops : 0;
			candidate.minDistance = candidate.sound->minDistance;
			candidate.maxDistance = candidate.sound->maxDistance;
			candidate.group->channels.push_back(&candidate);
			*channel = reinterpret_cast<Channel*>(&candidate);
			return FMOD_OK;
		}
		return FMOD_ERR_CHANNEL_ALLOC;
	}

	FMOD_RESULT System::getChannel(int index, Channel** channel) {
		std::scoped_lock lock(s_Guard);
		if (index < 0 || index >= static_cast<int>(s_Channels.size()) || !s_Channels[index].active) {
			return FMOD_ERR_INVALID_HANDLE;
		}
		*channel = reinterpret_cast<Channel*>(&s_Channels[index]);
		return FMOD_OK;
	}

	FMOD_RESULT Sound::release() {
		std::vector<::Channel*> playing;
		{
			std::scoped_lock lock(s_Guard);
			for (::Channel& channel: s_Channels) {
				if (channel.active && channel.sound == &GetSound(this)) {
					playing.push_back(&channel);
				}
			}
		}
		StopAll(playing);
		delete &GetSound(this);
		return FMOD_OK;
	}
	FMOD_RESULT Sound::set3DMinMaxDistance(float min, float max) { LOCKED(GetSound(this).minDistance = min; GetSound(this).maxDistance = max); }
	FMOD_RESULT Sound::getLength(unsigned int* length, FMOD_TIMEUNIT) { *length = static_cast<unsigned int>(GetSound(this).length * 1000.0); return FMOD_OK; }
	FMOD_RESULT Sound::setMode(FMOD_MODE mode) { LOCKED(GetSound(this).mode = mode); }
	FMOD_RESULT Sound::setLoopCount(int loops) { LOCKED(GetSound(this).loops = loops); }

	FMOD_RESULT DSP::release() {
		std::scoped_lock lock(s_Guard);
		Dsp* dsp = reinterpret_cast<Dsp*>(this);
		for (::Channel& channel: s_Channels) {
			std::erase(channel.dsps, dsp);
		}
		delete dsp;
		return FMOD_OK;
	}
	FMOD_RESULT DSP::setParameterFloat(int index, float value) { LOCKED(reinterpret_cast<Dsp*>(this)->parameters[index] = value); }

	FMOD_RESULT ChannelGroup::addGroup(ChannelGroup*, bool, DSPConnection**) { return FMOD_OK; } // Every group feeds the master bus.
	FMOD_RESULT ChannelGroup::getNumChannels(int* count) { LOCKED(*count = static_cast<int>(GetGroup(this).channels.size())); }
	FMOD_RESULT ChannelGroup::getChannel(int index, Channel** channel) {
		std::scoped_lock lock(s_Guard);
		const auto& channels = GetGroup(this).channels;
		if (index < 0 || index >= static_cast<int>(channels.size())) {
			return FMOD_ERR_INVALID_PARAM;
		}
		*channel = reinterpret_cast<Channel*>(channels[index]);
		return FMOD_OK;
	}

	FMOD_RESULT Channel::setPriority(int) { return FMOD_OK; }
	FMOD_RESULT Channel::getIndex(int* index) { *index = ::GetChannel(this).index; return FMOD_OK; }
	FMOD_RESULT Channel::getCurrentSound(Sound** sound) { LOCKED(*sound = reinterpret_cast<Sound*>(::GetChannel(this).sound)); }
	FMOD_RESULT Channel::getLoopCount(int* loops) { LOCKED(*loops = ::GetChannel(this).loops); }
	FMOD_RESULT Channel::setLoopCount(int loops) {
		std::scoped_lock lock(s_Guard);
		::Channel& channel = ::GetChannel(this);
		channel.position = std::fmod(channel.position, channel.sound->length);
		channel.loops = loops;
		return FMOD_OK;
	}

	FMOD_RESULT ChannelControl::stop() {
		if (!Get(this).isGroup) {
			Stop(::GetChannel(this));
			return FMOD_OK;
		}
		std::vector<::Channel*> channels;
		{
			std::scoped_lock lock(s_Guard);
			for (const Group& group: s_Groups) {
				if (&group == &Get(this) || &Get(this) == &s_Groups[0]) {
					channels.insert(channels.end(), group.channels.begin(), group.channels.end());
				}
			}
		}
		StopAll(channels);
		return FMOD_OK;
	}
	FMOD_RESULT ChannelControl::setPaused(bool paused) { LOCKED(Get(this).paused = paused); }
	FMOD_RESULT ChannelControl::setVolume(float volume) { LOCKED(Get(this).volume = volume); }
	FMOD_RESULT ChannelControl::getVolume(float* volume) { LOCKED(*volume = Get(this).volume); }
	FMOD_RESULT ChannelControl::getAudibility(float* audibility) {
		std::scoped_lock lock(s_Guard);
		const ::Channel& channel = ::GetChannel(this);
		*audibility = static_cast<float>(GetMix(channel).gain) * channel.group->Gain() * s_Groups[0].Gain();
		return FMOD_OK;
	}
	FMOD_RESULT ChannelControl::setPitch(float pitch) { LOCKED(Get(this).pitch = pitch); }
	FMOD_RESULT ChannelControl::setMute(bool mute) { LOCKED(Get(this).muted = mute); }
	FMOD_RESULT ChannelControl::getMode(FMOD_MODE* mode) { LOCKED(*mode = ::GetChannel(this).sound->mode); }
	FMOD_RESULT ChannelControl::setCallback(FMOD_CHANNELCONTROL_CALLBACK callback) { LOCKED(::GetChannel(this).callback = callback); }
	FMOD_RESULT ChannelControl::isPlaying(bool* playing) { LOCKED(*playing = Get(this).isGroup ? !reinterpret_cast<Group*>(this)->channels.empty() : ::GetChannel(this).active); }
	FMOD_RESULT ChannelControl::setPan(float pan) { LOCKED(::GetChannel(this).pan = pan); }
	FMOD_RESULT ChannelControl::getDSPClock(unsigned long long* clock, unsigned long long* parentClock) {
		if (clock) {
			*clock = Clock();
		}
		if (parentClock) {
			*parentClock = Clock();
		}
		return FMOD_OK;
	}
	FMOD_RESULT ChannelControl::addFadePoint(unsigned long long clock, float volume) { LOCKED(::GetChannel(this).fadePoints.emplace_back(clock, volume)); }
	FMOD_RESULT ChannelControl::getDSP(int index, DSP** dsp) {
		std::scoped_lock lock(s_Guard);
		if (index < 0 || index >= static_cast<int>(Get(this).dsps.size())) {
			return FMOD_ERR_INVALID_PARAM;
		}
		*dsp = reinterpret_cast<DSP*>(Get(this).dsps[index]);
		return FMOD_OK;
	}
	FMOD_RESULT ChannelControl::addDSP(int index, DSP* dsp) {
		std::scoped_lock lock(s_Guard);
		auto& dsps = Get(this).dsps;
		dsps.insert(dsps.begin() + std::clamp(index, 0, static_cast<int>(dsps.size())), reinterpret_cast<Dsp*>(dsp));
		return FMOD_OK;
	}
	FMOD_RESULT ChannelControl::set3DAttributes(const FMOD_VECTOR* position, const FMOD_VECTOR*) { LOCKED(::GetChannel(this).position3D = *position); }
	FMOD_RESULT ChannelControl::get3DAttributes(FMOD_VECTOR* position, FMOD_VECTOR*) { LOCKED(*position = ::GetChannel(this).position3D); }
	FMOD_RESULT ChannelControl::get3DMinMaxDistance(float* min, float* max) { LOCKED(*min = ::GetChannel(this).minDistance; *max = ::GetChannel(this).maxDistance); }
	FMOD_RESULT ChannelControl::set3DLevel(float level) { LOCKED(::GetChannel(this).level3D = level); }
	FMOD_RESULT ChannelControl::get3DLevel(float* level) { LOCKED(*level = ::GetChannel(this).level3D); }
	FMOD_RESULT ChannelControl::setUserData(void* data) { LOCKED(Get(this).userData = data); }
	FMOD_RESULT ChannelControl::getUserData(void** data) { LOCKED(*data = Get(this).userData); }
} // namespace FMOD
