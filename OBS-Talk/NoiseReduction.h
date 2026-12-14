// NoiseReduction.h : Optional background-noise reduction for the speech microphone (Settings > Microphone).
//
// Off and ExternalApp use SAPI's own microphone input (see SpeechRecognizer.cpp). Every other method captures the
// microphone itself, always in shared mode so OBS and other apps can keep using it, cleans the audio on a
// background thread and delivers 16 kHz, 16-bit mono PCM through a blocking IStream that SAPI reads like a live
// microphone (ISpStream::SetBaseStream):
//   - WindowsVoice:    WASAPI capture as a communications (voice-call) stream, so Windows applies its own voice
//                      processing (Voice Clarity on Windows 11, or the microphone driver's noise suppression).
//   - VoiceCaptureDsp: the Windows Voice Capture DSP (CLSID_CWMAudioAEC) in source mode: noise suppression and
//                      automatic gain control, no echo cancellation.
//   - Speex:           SpeexDSP preprocessor noise suppression (third_party/speexdsp).
//   - RNNoise:         RNNoise neural-network noise suppression (third_party/rnnoise).
//   - ExternalApp:     no processing in OBS-Talk; the user picks the virtual microphone of a noise-cancelling app
//                      (NVIDIA Broadcast, Windows Studio Effects, ...) in the device list.
// The user-facing descriptions (Description, TryFirstText) are shown in the Microphone window; keep them in step
// with the "Noise Reduction" help topic in HelpWindow.cpp.
// LOGGING: log processor start/stop, the capture format and every capture or processing failure (see Logger.h).

#pragma once

#include <windows.h>
#include <mmreg.h>

#include <memory>
#include <string>

struct IStream;

namespace NoiseReduction
{
	enum class Method { Off, WindowsVoice, RNNoise, Speex, VoiceCaptureDsp, ExternalApp };
	enum class Strength { Light, Medium, Strong };

	// Every method in the order the Microphone window lists them.
	constexpr Method kMethods[] = { Method::Off, Method::WindowsVoice, Method::RNNoise, Method::Speex,
									Method::VoiceCaptureDsp, Method::ExternalApp };
	constexpr Strength kStrengths[] = { Strength::Light, Strength::Medium, Strength::Strong };

	const wchar_t* Name(Method method);
	const wchar_t* Name(Strength strength);
	// Values stored in Settings.json ("audio" section); unknown values read as Off and Medium.
	const char* Key(Method method);
	const char* Key(Strength strength);
	Method MethodFromKey(const std::string& key);
	Strength StrengthFromKey(const std::string& key);
	// Whether the method has a Strength setting (Speex and RNNoise).
	bool HasStrength(Method method);
	// Whether OBS-Talk processes the audio itself (a Processor is needed); false for Off and ExternalApp.
	bool NeedsProcessor(Method method);
	// "RNNoise (Medium)", "Off", ...; for the Status window and the log.
	std::wstring Describe(Method method, Strength strength);
	// What the method does, its advantages and disadvantages; lines separated by "\r\n".
	std::wstring Description(Method method);
	// Which method to try first; lines separated by "\r\n".
	std::wstring TryFirstText();

	// The format of Processor::Stream: 16 kHz, 16-bit mono PCM.
	const WAVEFORMATEX& OutputFormat();

	// Captures a microphone and cleans it with one method. Thread safe.
	class Processor
	{
	public:
		Processor();
		~Processor();
		Processor(const Processor&) = delete;
		Processor& operator=(const Processor&) = delete;

		// Opens the microphone (endpoint ID, empty = Windows default recording device) in shared mode and starts
		// cleaning it with 'method' (NeedsProcessor must be true). Returns false with 'error' set if the microphone
		// or the method cannot be started.
		bool Start(Method method, Strength strength, const std::wstring& endpointId, std::wstring& error);
		// Stops capturing. A pending Stream() Read returns the audio it has, which SAPI sees as the end of the stream.
		void Stop();
		// The cleaned audio in OutputFormat(), for ISpStream::SetBaseStream. Read blocks until audio is available.
		// Valid from Start until the Processor is destroyed; the stream itself stays alive while referenced.
		IStream* Stream() const;
		// The highest output level (0..1) since the last call; for a level meter.
		float TakePeak();
		// After the microphone was lost while running (the stream has ended), why; empty otherwise.
		std::wstring Error() const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m;
	};
}
