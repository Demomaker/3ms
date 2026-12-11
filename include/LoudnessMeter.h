/*
 * LoudnessMeter.h - BS.1770 loudness measurement for the master output
 *
 * Copyright (c) 2026 LMMS Developers
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A BASIS OF ANY KIND, either express
 * or implied.  See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_LOUDNESS_METER_H
#define LMMS_LOUDNESS_METER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

#include <samplerate.h>

#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace lmms
{

//! @brief BS.1770 loudness meter for the stereo master output.
//!
//! Audio arriving at any engine sample rate is resampled to 48 kHz
//! with libsamplerate (the rate the standard K-weighting coefficients
//! are defined at), K-weighted, and measured as:
//!
//! - Momentary loudness: 400 ms sliding window
//! - Short-term loudness: 3 s sliding window
//! - Integrated loudness: BS.1770-4 gated measurement over 400 ms
//!   blocks (75% overlap) with absolute (-70 LUFS) and relative
//!   (-10 LU) gates, over everything processed since reset()
//! - True peak: maximum absolute sample after 4x oversampling (192 kHz)
//! - Loudness range: 95th - 10th percentile of short-term values
//!
//! Threading: process() runs on the audio thread; it performs no
//! allocation after reset() except rare SRC buffer growth at stream
//! start, and publishes results through atomics. values() is safe to
//! call from the GUI thread.
class LoudnessMeter
{
public:
	LoudnessMeter();
	~LoudnessMeter();

	LoudnessMeter( const LoudnessMeter & ) = delete;
	LoudnessMeter & operator=( const LoudnessMeter & ) = delete;

	//! (Re)initialize for the given input sample rate and clear all
	//! measurement state. Call when the engine rate changes.
	void reset( sample_rate_t sampleRate );

	//! Feed interleaved stereo frames at the rate given to reset().
	//! Called from the audio thread (post master-gain tap).
	void process( std::span<const SampleFrame> frames );

	struct Values
	{
		float momentary = -1.0f / 0.0f;    //!< LUFS, -inf when silent/no data
		float shortTerm = -1.0f / 0.0f;    //!< LUFS
		float integrated = -1.0f / 0.0f;   //!< LUFS (gated)
		float truePeakDb = -1.0f / 0.0f;   //!< dBTP
		float loudnessRange = -1.0f / 0.0f; //!< LU, -inf until enough data
	};

	Values values() const;

private:
	struct Biquad
	{
		float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
		float a1 = 0.0f, a2 = 0.0f;
		float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

		float process( float x )
		{
			const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
			x2 = x1; x1 = x;
			y2 = y1; y1 = y;
			return y;
		}
	};

	void process48k( const float * interleaved, std::size_t frames );
	void updateBlockValues();

	// K-weighting filters (ITU-R BS.1770-4, 48 kHz coefficients).
	// Pre-filter ("shelf") then RLB ("high-shelf"/high-pass), per channel.
	Biquad m_preFilter[2] = {
		{1.53512485958697f, -2.69169618940638f, 1.19839281085285f,
		 -1.69065929318241f, 0.73248077421585f},
		{1.53512485958697f, -2.69169618940638f, 1.19839281085285f,
		 -1.69065929318241f, 0.73248077421585f}};
	Biquad m_rlbFilter[2] = {
		{1.0f, -2.0f, 1.0f, -1.99004745483398f, 0.99007225036621f},
		{1.0f, -2.0f, 1.0f, -1.99004745483398f, 0.99007225036621f}};

	// Streaming resamplers (libsamplerate), created in reset().
	SRC_STATE * m_srcTo48k = nullptr;
	SRC_STATE * m_srcTo192k = nullptr;
	sample_rate_t m_inputRate = 48000;
	std::vector<float> m_srcIn;
	std::vector<float> m_src48Out;
	std::vector<float> m_srcTpOut;

	// Ring buffers of per-sample squared sums (both channels summed
	// after K-weighting), at 48 kHz: 400 ms (momentary/block) and
	// 3 s (short-term).
	static constexpr std::size_t BLOCK_MS = 100;
	static constexpr std::size_t SAMPLES_400MS = 19200;   // 0.4s * 48000
	static constexpr std::size_t SAMPLES_3S = 144000;     // 3s * 48000
	std::vector<float> m_ring400;
	std::vector<float> m_ring3s;
	std::size_t m_ring400Head = 0;
	std::size_t m_ring3sHead = 0;
	double m_ring400Sum = 0.0;
	double m_ring3sSum = 0.0;
	uint64_t m_total48Samples = 0;
	uint32_t m_samplesSinceBlock = 0;

	// Gated integrated loudness: per-100ms block mean-square energies
	// (block loudness = -0.691 + 10*log10(energy)).
	std::vector<double> m_blockEnergies;

	// Short-term history for loudness range; guarded because it is
	// appended on the audio thread (once per 100 ms) and read from
	// the GUI thread in values().
	mutable std::mutex m_historyMutex;
	std::vector<float> m_shortTermHistory;

	std::atomic<float> m_momentary{-1.0f / 0.0f};
	std::atomic<float> m_shortTerm{-1.0f / 0.0f};
	std::atomic<float> m_integrated{-1.0f / 0.0f};
	std::atomic<float> m_truePeakLinear{0.0f};
};

} // namespace lmms

#endif // LMMS_LOUDNESS_METER_H
