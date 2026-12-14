// NoiseReduction.cpp : Microphone capture with optional noise reduction for SAPI (see NoiseReduction.h).
// LOGGING: log processor start/stop, the capture format and every capture or processing failure (see Logger.h).

#include "framework.h"
#include "NoiseReduction.h"
#include "Logger.h"

#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <dmo.h>
#include <uuids.h>
#include <wmcodecdsp.h>
#include <propsys.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "third_party/rnnoise/rnnoise.h"
#include "third_party/speexdsp/include/speex/speex_preprocess.h"
#include "third_party/speexdsp/include/speex/speex_resampler.h"

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "wmcodecdspuuid.lib")
#pragma comment(lib, "dmoguids.lib")
#pragma comment(lib, "strmiids.lib")

using Microsoft::WRL::ComPtr;

namespace NoiseReduction
{
namespace
{
	constexpr DWORD  kOutputRate = 16000;
	constexpr size_t kMaxBufferedBytes = kOutputRate * 2 * 2;  // 2 seconds; older audio is dropped when nobody reads
	constexpr int    kResampleQuality = 5;                      // SpeexDSP resampler, 0 (fast) .. 10 (best)
	constexpr UINT   kRnnoiseRate = 48000;
	constexpr int    kSpeexFrame = 320;                          // 20 ms at 16 kHz
	constexpr HRESULT kNoActiveRenderStream = static_cast<HRESULT>(0x87CC000A);  // WMAAECMA_E_NO_ACTIVE_RENDER_STREAM

	struct MethodInfo
	{
		Method         method;
		const char*    key;
		const wchar_t* name;
	};
	constexpr MethodInfo kMethodInfo[] = {
		{ Method::Off,             "off",               L"Off" },
		{ Method::WindowsVoice,    "windows-voice",     L"Windows voice processing (Voice Clarity)" },
		{ Method::RNNoise,         "rnnoise",           L"RNNoise (AI noise suppression)" },
		{ Method::Speex,           "speex",             L"SpeexDSP (lightest)" },
		{ Method::VoiceCaptureDsp, "voice-capture-dsp", L"Windows Voice Capture DSP" },
		{ Method::ExternalApp,     "external-app",      L"Noise-cancelling app (NVIDIA Broadcast, ...)" },
	};

	const MethodInfo& InfoOf(Method method)
	{
		for (const MethodInfo& info : kMethodInfo)
			if (info.method == method) return info;
		return kMethodInfo[0];
	}

	// A live audio stream for SAPI: Read blocks until the requested audio has been captured. After Close, Read returns
	// what is left (fewer bytes than requested), which SAPI treats as the end of the stream.
	class AudioPipe final : public IStream
	{
	public:
		STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
		{
			if (!ppv) return E_POINTER;
			if (riid == __uuidof(IUnknown) || riid == __uuidof(ISequentialStream) || riid == __uuidof(IStream))
			{
				*ppv = static_cast<IStream*>(this);
				AddRef();
				return S_OK;
			}
			*ppv = nullptr;
			return E_NOINTERFACE;
		}
		STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
		STDMETHODIMP_(ULONG) Release() override
		{
			const ULONG refs = --m_refs;
			if (refs == 0) delete this;
			return refs;
		}

		STDMETHODIMP Read(void* pv, ULONG cb, ULONG* pcbRead) override
		{
			if (!pv && cb) return STG_E_INVALIDPOINTER;
			std::unique_lock<std::mutex> lock(m_lock);
			m_ready.wait(lock, [&] { return m_closed || m_data.size() >= cb; });
			const ULONG n = static_cast<ULONG>((std::min)(static_cast<size_t>(cb), m_data.size()));
			std::copy_n(m_data.begin(), n, static_cast<BYTE*>(pv));
			m_data.erase(m_data.begin(), m_data.begin() + n);
			m_position += n;
			if (pcbRead) *pcbRead = n;
			return S_OK;
		}
		STDMETHODIMP Write(const void*, ULONG, ULONG* pcbWritten) override
		{
			if (pcbWritten) *pcbWritten = 0;
			return STG_E_ACCESSDENIED;
		}
		// Only "where am I" seeks are possible on a live stream.
		STDMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* newPosition) override
		{
			std::lock_guard<std::mutex> lock(m_lock);
			const bool here = (origin == STREAM_SEEK_CUR && move.QuadPart == 0) ||
				(origin == STREAM_SEEK_SET && move.QuadPart >= 0 && static_cast<ULONGLONG>(move.QuadPart) == m_position);
			if (!here) return STG_E_INVALIDFUNCTION;
			if (newPosition) newPosition->QuadPart = m_position;
			return S_OK;
		}
		STDMETHODIMP SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }
		STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
		STDMETHODIMP Commit(DWORD) override { return S_OK; }
		STDMETHODIMP Revert() override { return E_NOTIMPL; }
		STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
		STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
		STDMETHODIMP Stat(STATSTG* stat, DWORD) override
		{
			if (!stat) return STG_E_INVALIDPOINTER;
			*stat = {};
			stat->type = STGTY_STREAM;
			stat->cbSize.QuadPart = MAXLONGLONG;  // a live stream has no known end
			stat->grfMode = STGM_READ;
			return S_OK;
		}
		STDMETHODIMP Clone(IStream** stream) override
		{
			if (stream) *stream = nullptr;
			return E_NOTIMPL;
		}

		void Push(const int16_t* samples, size_t count)
		{
			if (!count) return;
			std::lock_guard<std::mutex> lock(m_lock);
			if (m_closed) return;
			const BYTE* bytes = reinterpret_cast<const BYTE*>(samples);
			m_data.insert(m_data.end(), bytes, bytes + count * sizeof(int16_t));
			if (m_data.size() > kMaxBufferedBytes)
				m_data.erase(m_data.begin(), m_data.begin() + (m_data.size() - kMaxBufferedBytes));
			m_ready.notify_all();
		}

		void Close()
		{
			std::lock_guard<std::mutex> lock(m_lock);
			m_closed = true;
			m_ready.notify_all();
		}

	private:
		~AudioPipe() = default;

		std::atomic<ULONG>      m_refs{ 1 };
		std::mutex              m_lock;
		std::condition_variable m_ready;
		std::deque<BYTE>        m_data;
		ULONGLONG               m_position = 0;
		bool                    m_closed = false;
	};

	// Output buffer for the Voice Capture DSP.
	class MediaBuffer final : public IMediaBuffer
	{
	public:
		explicit MediaBuffer(DWORD size) : m_data(size) {}

		STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
		{
			if (!ppv) return E_POINTER;
			if (riid == __uuidof(IUnknown) || riid == __uuidof(IMediaBuffer))
			{
				*ppv = static_cast<IMediaBuffer*>(this);
				AddRef();
				return S_OK;
			}
			*ppv = nullptr;
			return E_NOINTERFACE;
		}
		STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
		STDMETHODIMP_(ULONG) Release() override
		{
			const ULONG refs = --m_refs;
			if (refs == 0) delete this;
			return refs;
		}
		STDMETHODIMP SetLength(DWORD length) override
		{
			if (length > m_data.size()) return E_INVALIDARG;
			m_length = length;
			return S_OK;
		}
		STDMETHODIMP GetMaxLength(DWORD* maxLength) override
		{
			if (!maxLength) return E_POINTER;
			*maxLength = static_cast<DWORD>(m_data.size());
			return S_OK;
		}
		STDMETHODIMP GetBufferAndLength(BYTE** buffer, DWORD* length) override
		{
			if (!buffer && !length) return E_POINTER;
			if (buffer) *buffer = m_data.data();
			if (length) *length = m_length;
			return S_OK;
		}

	private:
		~MediaBuffer() = default;

		std::atomic<ULONG> m_refs{ 1 };
		std::vector<BYTE>  m_data;
		DWORD              m_length = 0;
	};

	enum class SampleType { Unsupported, Float32, Int16, Int24, Int32 };

	SampleType SampleTypeOf(const WAVEFORMATEX* format)
	{
		WORD tag = format->wFormatTag;
		if (tag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
		{
			const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
			if (extensible->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) tag = WAVE_FORMAT_IEEE_FLOAT;
			else if (extensible->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) tag = WAVE_FORMAT_PCM;
		}
		if (tag == WAVE_FORMAT_IEEE_FLOAT && format->wBitsPerSample == 32) return SampleType::Float32;
		if (tag == WAVE_FORMAT_PCM)
		{
			switch (format->wBitsPerSample)
			{
			case 16: return SampleType::Int16;
			case 24: return SampleType::Int24;
			case 32: return SampleType::Int32;
			}
		}
		return SampleType::Unsupported;
	}

	float ReadSample(const BYTE* p, SampleType type)
	{
		switch (type)
		{
		case SampleType::Float32: { float v; std::memcpy(&v, p, sizeof(v)); return v; }
		case SampleType::Int16:   { int16_t v; std::memcpy(&v, p, sizeof(v)); return v / 32768.0f; }
		case SampleType::Int24:
		{
			const int32_t v = static_cast<int32_t>((static_cast<uint32_t>(p[0]) << 8) | (static_cast<uint32_t>(p[1]) << 16) |
												   (static_cast<uint32_t>(p[2]) << 24)) >> 8;
			return v / 8388608.0f;
		}
		case SampleType::Int32:   { int32_t v; std::memcpy(&v, p, sizeof(v)); return v / 2147483648.0f; }
		default: return 0.0f;
		}
	}

	// Averages the channels of 'frames' captured frames into 'mono'.
	void ToMono(const BYTE* data, UINT32 frames, const WAVEFORMATEX* format, SampleType type, std::vector<float>& mono)
	{
		const UINT channels = (std::max)(static_cast<UINT>(format->nChannels), 1u);
		const UINT sampleBytes = format->nBlockAlign / channels;
		mono.resize(frames);
		for (UINT32 f = 0; f < frames; ++f)
		{
			const BYTE* frame = data + static_cast<size_t>(f) * format->nBlockAlign;
			float sum = 0.0f;
			for (UINT c = 0; c < channels; ++c)
				sum += ReadSample(frame + c * sampleBytes, type);
			mono[f] = sum / channels;
		}
	}

	std::wstring FormatText(const WAVEFORMATEX* format)
	{
		const wchar_t* type = L"unsupported";
		switch (SampleTypeOf(format))
		{
		case SampleType::Float32: type = L"32-bit float"; break;
		case SampleType::Int16:   type = L"16-bit"; break;
		case SampleType::Int24:   type = L"24-bit"; break;
		case SampleType::Int32:   type = L"32-bit"; break;
		default: break;
		}
		return std::to_wstring(format->nSamplesPerSec) + L" Hz, " + std::to_wstring(format->nChannels) + L" channel(s), " + type;
	}

	std::wstring Failure(const wchar_t* what, HRESULT hr)
	{
		return std::wstring(what) + L" failed: " + Logger::HResult(hr);
	}

	HRESULT OpenCaptureDevice(IMMDeviceEnumerator* enumerator, const std::wstring& endpointId, ComPtr<IMMDevice>& device)
	{
		HRESULT hr = endpointId.empty() ? enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device)
										: enumerator->GetDevice(endpointId.c_str(), &device);
		DWORD state = 0;
		if (SUCCEEDED(hr) && SUCCEEDED(device->GetState(&state)) && state != DEVICE_STATE_ACTIVE)
			hr = HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
		return hr;
	}

	void Resample(SpeexResamplerState* resampler, UINT inRate, UINT outRate, const float* in, size_t count, std::vector<float>& out)
	{
		while (count > 0)
		{
			spx_uint32_t inLength = static_cast<spx_uint32_t>((std::min)(count, static_cast<size_t>(4800)));
			spx_uint32_t outLength = static_cast<spx_uint32_t>(static_cast<uint64_t>(inLength) * outRate / inRate + 64);
			const size_t base = out.size();
			out.resize(base + outLength);
			speex_resampler_process_float(resampler, 0, in, &inLength, out.data() + base, &outLength);
			out.resize(base + outLength);
			if (inLength == 0) break;
			in += inLength;
			count -= inLength;
		}
	}

	// The in-app part of the WASAPI methods: mono audio at the capture rate in, cleaned 16 kHz audio out.
	class Cleaner
	{
	public:
		Cleaner() = default;
		Cleaner(const Cleaner&) = delete;
		Cleaner& operator=(const Cleaner&) = delete;
		~Cleaner()
		{
			if (m_toProcessing) speex_resampler_destroy(m_toProcessing);
			if (m_toOutput) speex_resampler_destroy(m_toOutput);
			if (m_speex) speex_preprocess_state_destroy(m_speex);
			if (m_rnnoise) rnnoise_destroy(m_rnnoise);
		}

		bool Init(Method method, Strength strength, UINT inputRate, std::wstring& error)
		{
			m_inputRate = inputRate;
			m_rate = method == Method::RNNoise ? kRnnoiseRate : kOutputRate;
			int err = 0;
			if (m_inputRate != m_rate)
			{
				m_toProcessing = speex_resampler_init(1, m_inputRate, m_rate, kResampleQuality, &err);
				if (!m_toProcessing) { error = L"Creating the resampler failed (" + std::to_wstring(err) + L")"; return false; }
				speex_resampler_skip_zeros(m_toProcessing);
			}
			if (m_rate != kOutputRate)
			{
				m_toOutput = speex_resampler_init(1, m_rate, kOutputRate, kResampleQuality, &err);
				if (!m_toOutput) { error = L"Creating the resampler failed (" + std::to_wstring(err) + L")"; return false; }
				speex_resampler_skip_zeros(m_toOutput);
			}

			if (method == Method::Speex)
			{
				m_frame = kSpeexFrame;
				m_speex = speex_preprocess_state_init(kSpeexFrame, static_cast<int>(m_rate));
				if (!m_speex) { error = L"Starting SpeexDSP failed"; return false; }
				int on = 1, off = 0;
				int suppressDb = strength == Strength::Light ? -15 : strength == Strength::Medium ? -25 : -40;
				speex_preprocess_ctl(m_speex, SPEEX_PREPROCESS_SET_DENOISE, &on);
				speex_preprocess_ctl(m_speex, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &suppressDb);
				speex_preprocess_ctl(m_speex, SPEEX_PREPROCESS_SET_AGC, &off);
				speex_preprocess_ctl(m_speex, SPEEX_PREPROCESS_SET_DEREVERB, &off);
				m_samples.resize(m_frame);
			}
			else if (method == Method::RNNoise)
			{
				m_frame = static_cast<size_t>(rnnoise_get_frame_size());
				m_rnnoise = rnnoise_create(nullptr);
				if (!m_rnnoise) { error = L"Starting RNNoise failed"; return false; }
				// The share of the cleaned sound; the rest is the original, which keeps soft speech recognizable.
				m_wet = strength == Strength::Light ? 0.6f : strength == Strength::Medium ? 0.85f : 1.0f;
				m_in.assign(m_frame, 0.0f);
				m_out.assign(m_frame, 0.0f);
				m_dry.assign(m_frame, 0.0f);
			}
			return true;
		}

		// Appends the cleaned 16 kHz audio for 'count' mono samples (-1..1) at the capture rate to 'out'.
		void Process(const float* in, size_t count, std::vector<float>& out)
		{
			if (m_toProcessing) Resample(m_toProcessing, m_inputRate, m_rate, in, count, m_pending);
			else m_pending.insert(m_pending.end(), in, in + count);

			m_processed.clear();
			size_t used = 0;
			if (m_frame == 0)
			{
				m_processed.swap(m_pending);
				m_pending.clear();
			}
			else
			{
				for (; m_pending.size() - used >= m_frame; used += m_frame)
					ProcessFrame(m_pending.data() + used);
				m_pending.erase(m_pending.begin(), m_pending.begin() + used);
			}

			if (m_toOutput) Resample(m_toOutput, m_rate, kOutputRate, m_processed.data(), m_processed.size(), out);
			else out.insert(out.end(), m_processed.begin(), m_processed.end());
		}

	private:
		void ProcessFrame(const float* x)
		{
			if (m_speex)
			{
				for (size_t i = 0; i < m_frame; ++i)
					m_samples[i] = static_cast<spx_int16_t>(std::clamp(std::lround(x[i] * 32767.0f), -32768L, 32767L));
				speex_preprocess_run(m_speex, m_samples.data());
				for (size_t i = 0; i < m_frame; ++i)
					m_processed.push_back(m_samples[i] / 32768.0f);
			}
			else if (m_rnnoise)
			{
				for (size_t i = 0; i < m_frame; ++i)
					m_in[i] = x[i] * 32768.0f;
				rnnoise_process_frame(m_rnnoise, m_out.data(), m_in.data());
				// RNNoise's output is one frame late, so it is mixed with the previous input frame.
				for (size_t i = 0; i < m_frame; ++i)
					m_processed.push_back((m_wet * m_out[i] + (1.0f - m_wet) * m_dry[i]) / 32768.0f);
				m_dry.swap(m_in);
			}
		}

		UINT                  m_inputRate = kOutputRate;
		UINT                  m_rate = kOutputRate;   // processing rate
		size_t                m_frame = 0;            // 0 = no in-app processing
		SpeexResamplerState*  m_toProcessing = nullptr;
		SpeexResamplerState*  m_toOutput = nullptr;
		SpeexPreprocessState* m_speex = nullptr;
		DenoiseState*         m_rnnoise = nullptr;
		float                 m_wet = 1.0f;
		std::vector<float>    m_pending, m_processed, m_in, m_out, m_dry;
		std::vector<spx_int16_t> m_samples;
	};
}

const wchar_t* Name(Method method) { return InfoOf(method).name; }
const char* Key(Method method) { return InfoOf(method).key; }

Method MethodFromKey(const std::string& key)
{
	for (const MethodInfo& info : kMethodInfo)
		if (key == info.key) return info.method;
	return Method::Off;
}

const wchar_t* Name(Strength strength)
{
	switch (strength)
	{
	case Strength::Light:  return L"Light";
	case Strength::Strong: return L"Strong";
	default:               return L"Medium";
	}
}

const char* Key(Strength strength)
{
	switch (strength)
	{
	case Strength::Light:  return "light";
	case Strength::Strong: return "strong";
	default:               return "medium";
	}
}

Strength StrengthFromKey(const std::string& key)
{
	if (key == "light") return Strength::Light;
	if (key == "strong") return Strength::Strong;
	return Strength::Medium;
}

bool HasStrength(Method method)
{
	return method == Method::Speex || method == Method::RNNoise;
}

bool NeedsProcessor(Method method)
{
	return method != Method::Off && method != Method::ExternalApp;
}

std::wstring Describe(Method method, Strength strength)
{
	std::wstring text = Name(method);
	if (HasStrength(method))
		text += std::wstring(L", ") + Name(strength);
	return text;
}

std::wstring TryFirstText()
{
	return L"Which to try first:\r\n"
		L"1. Windows voice processing (Voice Clarity). Free, built into Windows, no extra CPU.\r\n"
		L"2. RNNoise, if noise still gets through or it changes (keyboard, game audio, music).\r\n"
		L"3. SpeexDSP, if your PC is slow or the noise is a steady hum or fan.\r\n"
		L"4. Windows Voice Capture DSP, if none of the above help.\r\n"
		L"If you have NVIDIA Broadcast or Windows Studio Effects, its microphone is often best (see that option).\r\n"
		L"Watch \"After reduction\" while you stay quiet: lower is better, as long as your voice still moves it. "
		L"Then say a few commands and check Speech > Last heard in the Status window. If words go missing, "
		L"use a lighter strength, another method or Off.";
}

std::wstring Description(Method method)
{
	switch (method)
	{
	case Method::WindowsVoice:
		return L"Windows voice processing (Voice Clarity)\r\n"
			L"Opens the microphone as a voice-call stream, so Windows cleans it the way it does for Teams or Phone Link: "
			L"Voice Clarity on Windows 11, or the noise suppression of your microphone's driver.\r\n"
			L"+ Built into Windows: nothing to install and no extra CPU in OBS-Talk.\r\n"
			L"+ Tuned for voices by Microsoft or your device maker; often also removes echo.\r\n"
			L"- What it does depends on your PC and microphone; on some it changes nothing.\r\n"
			L"- It is turned off if \"Audio enhancements\" is Off for the microphone in Windows Sound settings.\r\n"
			L"- Windows may lower other sounds while it is on, as it does during calls. If it does, open Control Panel > "
			L"Sound > Communications and choose \"Do nothing\".";
	case Method::RNNoise:
		return L"RNNoise (AI noise suppression)\r\n"
			L"A small neural network (RNNoise, by Xiph.Org and Mozilla) built into OBS-Talk that keeps voices and removes "
			L"other sounds.\r\n"
			L"+ Removes changing noise too: keyboard, mouse clicks, fans, game audio, music, TV.\r\n"
			L"+ Still light: about 1% of one CPU core and 10 ms of delay.\r\n"
			L"- Can clip soft or quiet words, which may lower accuracy; use Light or Medium if words go missing.\r\n"
			L"- Does not remove other people talking.\r\n"
			L"Strength: Light keeps 40% of the original sound, Medium 15%, Strong none.";
	case Method::Speex:
		return L"SpeexDSP (lightest)\r\n"
			L"Classic noise suppression (SpeexDSP, by Xiph.Org) built into OBS-Talk. It learns the steady background "
			L"noise and subtracts it.\r\n"
			L"+ The lightest choice: almost no CPU and 20 ms of delay.\r\n"
			L"+ Good at steady noise: fans, air conditioning, computer hum, hiss.\r\n"
			L"- Weak against changing noise: keyboard, clicks, music, game audio, voices.\r\n"
			L"- Strong settings can make your voice sound watery and lower accuracy.\r\n"
			L"Strength: Light removes up to 15 dB of noise, Medium 25 dB, Strong 40 dB.";
	case Method::VoiceCaptureDsp:
		return L"Windows Voice Capture DSP\r\n"
			L"The noise suppression and automatic gain control that Windows provides for voice-chat programs, without "
			L"echo cancellation.\r\n"
			L"+ Part of every Windows 10 and 11 PC: nothing to install, light on CPU.\r\n"
			L"+ Automatic gain evens out loud and quiet speech.\r\n"
			L"- Older technology: better at steady noise than at keyboard, game audio or voices.\r\n"
			L"- The automatic gain can raise background noise between your words.";
	case Method::ExternalApp:
		return L"Noise-cancelling app (NVIDIA Broadcast, Windows Studio Effects, ...)\r\n"
			L"Use the clean virtual microphone of an app you already have: NVIDIA Broadcast (NVIDIA RTX graphics), "
			L"Windows Studio Effects (Copilot+ PCs), Elgato Wave Link, SteelSeries Sonar, Krisp and others. Turn on "
			L"its noise removal, then choose its microphone in the Microphone list above. OBS-Talk adds no processing "
			L"of its own.\r\n"
			L"+ Usually the strongest noise removal, often with a GPU or NPU doing the work.\r\n"
			L"+ OBS can use the same clean microphone.\r\n"
			L"- Needs that app or hardware, which must be running while you use OBS-Talk.\r\n"
			L"- NVIDIA Broadcast uses the graphics card, which can cost a little game performance.";
	default:
		return L"Off\r\n"
			L"Speech recognition hears the microphone exactly as Windows delivers it.\r\n"
			L"+ Nothing added: no extra CPU and no delay.\r\n"
			L"+ Best in a quiet room or with a headset microphone close to your mouth.\r\n"
			L"- No help with background noise.";
	}
}

const WAVEFORMATEX& OutputFormat()
{
	static const WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, kOutputRate, kOutputRate * 2, 2, 16, 0 };
	return format;
}

struct Processor::Impl
{
	Method       method = Method::Off;
	Strength     strength = Strength::Medium;
	std::wstring endpointId;
	ComPtr<AudioPipe> pipe;
	std::thread  thread;
	std::atomic<bool>  stop{ false };
	std::atomic<float> peak{ 0.0f };

	mutable std::mutex      lock;   // guards the fields below
	std::condition_variable startedCv;
	bool         started = false;
	std::wstring startError;
	std::wstring runError;
	std::vector<int16_t> samples;   // capture thread only

	void Started(const std::wstring& error)
	{
		std::lock_guard<std::mutex> guard(lock);
		started = true;
		startError = error;
		startedCv.notify_all();
	}

	void Failed(const std::wstring& error)
	{
		LOG_ERROR(L"Noise reduction stopped: " + error);
		std::lock_guard<std::mutex> guard(lock);
		runError = error;
	}

	void Output(const int16_t* data, size_t count)
	{
		int maxAbs = 0;
		for (size_t i = 0; i < count; ++i)
			maxAbs = (std::max)(maxAbs, std::abs(static_cast<int>(data[i])));
		const float level = maxAbs / 32768.0f;
		float current = peak.load();
		while (level > current && !peak.compare_exchange_weak(current, level)) {}
		pipe->Push(data, count);
	}

	void Output(const std::vector<float>& data)
	{
		samples.resize(data.size());
		for (size_t i = 0; i < data.size(); ++i)
			samples[i] = static_cast<int16_t>(std::clamp(std::lround(data[i] * 32767.0f), -32768L, 32767L));
		Output(samples.data(), samples.size());
	}

	void Run()
	{
		const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(init))
			Started(Failure(L"Starting COM for the microphone", init));
		else if (method == Method::VoiceCaptureDsp)
			RunVoiceCaptureDsp();
		else
			RunWasapi();
		{
			std::lock_guard<std::mutex> guard(lock);
			if (!started)
			{
				started = true;
				startError = L"The microphone could not be started";
				startedCv.notify_all();
			}
		}
		pipe->Close();
		if (SUCCEEDED(init))
			CoUninitialize();
	}

	void RunWasapi()
	{
		ComPtr<IMMDeviceEnumerator> enumerator;
		ComPtr<IMMDevice> device;
		ComPtr<IAudioClient> client;
		ComPtr<IAudioCaptureClient> capture;
		WAVEFORMATEX* format = nullptr;
		SampleType type = SampleType::Unsupported;
		Cleaner cleaner;
		std::wstring error;

		HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		const wchar_t* step = L"Creating the capture event";
		HRESULT hr = event ? S_OK : HRESULT_FROM_WIN32(GetLastError());
		if (SUCCEEDED(hr)) { step = L"Listing the microphones"; hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)); }
		if (SUCCEEDED(hr)) { step = L"Finding the microphone"; hr = OpenCaptureDevice(enumerator.Get(), endpointId, device); }
		if (SUCCEEDED(hr)) { step = L"Opening the microphone"; hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf())); }
		if (SUCCEEDED(hr) && method == Method::WindowsVoice)
		{
			step = L"Asking Windows for voice processing";
			ComPtr<IAudioClient2> client2;
			hr = client.As(&client2);
			AudioClientProperties properties = {};
			properties.cbSize = sizeof(properties);
			properties.eCategory = AudioCategory_Communications;
			if (SUCCEEDED(hr)) hr = client2->SetClientProperties(&properties);
		}
		if (SUCCEEDED(hr)) { step = L"Reading the microphone format"; hr = client->GetMixFormat(&format); }
		if (SUCCEEDED(hr) && (type = SampleTypeOf(format)) == SampleType::Unsupported) hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
		if (SUCCEEDED(hr))
		{
			step = L"Opening the microphone in shared mode";
			hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 2000000, 0, format, nullptr);
		}
		if (SUCCEEDED(hr)) hr = client->SetEventHandle(event);
		if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&capture));
		if (SUCCEEDED(hr) && !cleaner.Init(method, strength, format->nSamplesPerSec, error))
			hr = E_FAIL;
		if (SUCCEEDED(hr)) { step = L"Starting the microphone"; hr = client->Start(); }
		if (FAILED(hr))
		{
			Started(error.empty() ? Failure(step, hr) : error);
			CoTaskMemFree(format);
			if (event) CloseHandle(event);
			return;
		}
		LOG_INFO(L"Noise reduction started: " + Describe(method, strength) + L"; capturing " + FormatText(format));
		Started(L"");

		std::vector<float> mono, cleaned;
		while (!stop)
		{
			WaitForSingleObject(event, 100);
			UINT32 packet = 0;
			while (!stop && SUCCEEDED(hr = capture->GetNextPacketSize(&packet)) && packet)
			{
				BYTE* data = nullptr;
				UINT32 frames = 0;
				DWORD flags = 0;
				if (FAILED(hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
				if (flags & AUDCLNT_BUFFERFLAGS_SILENT) mono.assign(frames, 0.0f);
				else ToMono(data, frames, format, type, mono);
				if (FAILED(hr = capture->ReleaseBuffer(frames))) break;
				cleaned.clear();
				cleaner.Process(mono.data(), mono.size(), cleaned);
				Output(cleaned);
			}
			if (FAILED(hr))
			{
				Failed(hr == AUDCLNT_E_DEVICE_INVALIDATED ? L"The microphone was unplugged or disabled"
														   : Failure(L"Reading the microphone", hr));
				break;
			}
		}
		client->Stop();
		CoTaskMemFree(format);
		CloseHandle(event);
	}

	// Voice Capture DSP in source mode: it opens the microphone itself and returns 16 kHz mono audio.
	void RunVoiceCaptureDsp()
	{
		ComPtr<IMediaObject> dmo;
		ComPtr<IPropertyStore> properties;
		ComPtr<MediaBuffer> buffer;
		buffer.Attach(new MediaBuffer(kOutputRate * 2));

		const wchar_t* step = L"Finding the microphone";
		int micIndex = -1;  // -1 = the Windows default recording device
		HRESULT hr = S_OK;
		if (!endpointId.empty())
		{
			// The DSP selects a microphone by its position in the list of active capture endpoints.
			ComPtr<IMMDeviceEnumerator> enumerator;
			ComPtr<IMMDeviceCollection> collection;
			UINT count = 0;
			hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
			if (SUCCEEDED(hr)) hr = enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
			if (SUCCEEDED(hr)) hr = collection->GetCount(&count);
			for (UINT i = 0; SUCCEEDED(hr) && i < count && micIndex < 0; ++i)
			{
				ComPtr<IMMDevice> device;
				LPWSTR id = nullptr;
				if (SUCCEEDED(collection->Item(i, &device)) && SUCCEEDED(device->GetId(&id)) && id &&
					_wcsicmp(id, endpointId.c_str()) == 0)
					micIndex = static_cast<int>(i);
				CoTaskMemFree(id);
			}
			if (SUCCEEDED(hr) && micIndex < 0) hr = HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
		}
		if (SUCCEEDED(hr)) { step = L"Starting the Windows Voice Capture DSP"; hr = CoCreateInstance(CLSID_CWMAudioAEC, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dmo)); }
		if (SUCCEEDED(hr)) hr = dmo.As(&properties);
		PROPVARIANT value;
		PropVariantInit(&value);
		if (SUCCEEDED(hr))
		{
			step = L"Setting up the Windows Voice Capture DSP";
			value.vt = VT_I4;
			value.lVal = SINGLE_CHANNEL_NSAGC;
			hr = properties->SetValue(MFPKEY_WMAAECMA_SYSTEM_MODE, value);
		}
		if (SUCCEEDED(hr))
		{
			value.vt = VT_BOOL;
			value.boolVal = VARIANT_TRUE;
			hr = properties->SetValue(MFPKEY_WMAAECMA_DMO_SOURCE_MODE, value);
		}
		if (SUCCEEDED(hr))
		{
			// Low word: microphone, high word: speaker (unused without echo cancellation); 0xFFFF = default.
			value.vt = VT_I4;
			value.lVal = static_cast<LONG>(0xFFFF0000u | (static_cast<ULONG>(micIndex) & 0xFFFFu));
			hr = properties->SetValue(MFPKEY_WMAAECMA_DEVICE_INDEXES, value);
		}
		if (SUCCEEDED(hr))
		{
			WAVEFORMATEX format = OutputFormat();
			DMO_MEDIA_TYPE type = {};
			type.majortype = MEDIATYPE_Audio;
			type.subtype = MEDIASUBTYPE_PCM;
			type.bFixedSizeSamples = TRUE;
			type.lSampleSize = format.nBlockAlign;
			type.formattype = FORMAT_WaveFormatEx;
			type.cbFormat = sizeof(format);
			type.pbFormat = reinterpret_cast<BYTE*>(&format);
			hr = dmo->SetOutputType(0, &type, 0);
		}
		if (SUCCEEDED(hr)) { step = L"Opening the microphone"; hr = dmo->AllocateStreamingResources(); }
		if (FAILED(hr))
		{
			Started(Failure(step, hr));
			return;
		}
		LOG_INFO(L"Noise reduction started: " + Describe(method, strength) + L"; microphone index " + std::to_wstring(micIndex));
		Started(L"");

		while (!stop)
		{
			DMO_OUTPUT_DATA_BUFFER output = {};
			output.pBuffer = buffer.Get();
			do
			{
				buffer->SetLength(0);
				output.dwStatus = 0;
				DWORD status = 0;
				hr = dmo->ProcessOutput(0, 1, &output, &status);
				if (hr == kNoActiveRenderStream) hr = S_FALSE;
				if (FAILED(hr)) break;
				BYTE* data = nullptr;
				DWORD length = 0;
				if (hr == S_OK && SUCCEEDED(buffer->GetBufferAndLength(&data, &length)) && length >= sizeof(int16_t))
					Output(reinterpret_cast<const int16_t*>(data), length / sizeof(int16_t));
			} while (!stop && (output.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE));
			if (FAILED(hr))
			{
				Failed(Failure(L"Reading the microphone through the Windows Voice Capture DSP", hr));
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		dmo->FreeStreamingResources();
	}
};

Processor::Processor() : m(std::make_unique<Impl>()) {}

Processor::~Processor()
{
	Stop();
}

bool Processor::Start(Method method, Strength strength, const std::wstring& endpointId, std::wstring& error)
{
	Stop();
	if (!NeedsProcessor(method))
	{
		error = std::wstring(Name(method)) + L" needs no processing";
		return false;
	}
	m = std::make_unique<Impl>();
	m->method = method;
	m->strength = strength;
	m->endpointId = endpointId;
	m->pipe.Attach(new AudioPipe());
	LOG_DEBUG(L"Starting noise reduction " + Describe(method, strength) + L" on " +
			  (endpointId.empty() ? std::wstring(L"the Windows default recording device") : endpointId));
	m->thread = std::thread(&Impl::Run, m.get());
	{
		std::unique_lock<std::mutex> lock(m->lock);
		m->startedCv.wait(lock, [&] { return m->started; });
		error = m->startError;
	}
	if (error.empty())
		return true;
	LOG_WARN(L"Noise reduction " + Describe(method, strength) + L" could not start: " + error);
	Stop();
	return false;
}

void Processor::Stop()
{
	if (!m->thread.joinable())
		return;
	m->stop = true;
	if (m->pipe)
		m->pipe->Close();
	m->thread.join();
	LOG_DEBUG(L"Noise reduction stopped: " + Describe(m->method, m->strength));
}

IStream* Processor::Stream() const
{
	return m->pipe.Get();
}

float Processor::TakePeak()
{
	return m->peak.exchange(0.0f);
}

std::wstring Processor::Error() const
{
	std::lock_guard<std::mutex> guard(m->lock);
	return m->runError;
}
}
