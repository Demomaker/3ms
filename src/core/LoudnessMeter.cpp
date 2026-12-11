/*
 * LoudnessMeter.cpp - BS.1770 loudness measurement for the master output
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

#include "LoudnessMeter.h"

#include <samplerate.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace lmms
{

namespace
{

constexpr float NEG_INF = -std::numeric_limits<float>::infinity();

// BS.1770 loudness offset: loudness = -0.691 + 10*log10(z)
constexpr double LOUDNESS_OFFSET = -0.691;

// K-weighting coefficients at 48 kHz (ITU-R BS.1770-4).
// Pre-filter ("shelf"):
constexpr float PRE_B[] = {1.53512485958697f, -2.69169618940638f, 1.19839281085285f};
constexpr float PRE_A[] = {-1.69065929318241f, 0.73248077421585f};
// RLB ("high-pass"):
constexpr float RLB_B[] = {1.0f, -2.0f, 1.0f};
constexpr float RLB_A[] = {-1.99004745483398f, 0.99007225036621f};

float loudnessFromMeanSquare( double meanSquare )
{
	if( meanSquare <= 0.0 )
	{
		return NEG_INF;
	}
	return static_cast<float>( LOUDNESS_OFFSET + 10.0 * std::log10( meanSquare ) );
}

} // namespace

LoudnessMeter::LoudnessMeter()
{
	reset( 48000 );
}

LoudnessMeter::~LoudnessMeter()
{
	if( m_srcTo48k )
	{
		src_delete( m_srcTo48k );
	}
	if( m_srcTo192k )
	{
		src_delete( m_srcTo192k );
	}
}




void LoudnessMeter::reset( sample_rate_t sampleRate )
{
	if( m_srcTo48k )
	{
		src_delete( m_srcTo48k );
		m_srcTo48k = nullptr;
	}
	if( m_srcTo192k )
	{
		src_delete( m_srcTo192k );
		m_srcTo192k = nullptr;
	}

	m_inputRate = sampleRate > 0 ? sampleRate : 48000;

	int err = 0;
	m_srcTo48k = src_new( SRC_SINC_MEDIUM_QUALITY, 2, &err );
	if( err )
	{
		m_srcTo48k = nullptr;
	}
	m_srcTo192k = src_new( SRC_SINC_MEDIUM_QUALITY, 2, &err );
	if( err )
	{
		m_srcTo192k = nullptr;
	}

	// Generous fixed capacities so process() does not allocate during
	// steady-state playback (growth only if a single block exceeds them).
	m_srcIn.assign( 16384, 0.0f );
	m_src48Out.assign( 32768, 0.0f );
	m_srcTpOut.assign( 65536, 0.0f );

	for( int ch = 0; ch < 2; ++ch )
	{
		Biquad pre, rlb;
		pre.b0 = PRE_B[0]; pre.b1 = PRE_B[1]; pre.b2 = PRE_B[2];
		pre.a1 = PRE_A[0]; pre.a2 = PRE_A[1];
		rlb.b0 = RLB_B[0]; rlb.b1 = RLB_B[1]; rlb.b2 = RLB_B[2];
		rlb.a1 = RLB_A[0]; rlb.a2 = RLB_A[1];
		m_preFilter[ch] = pre;
		m_rlbFilter[ch] = rlb;
	}

	m_ring400.assign( SAMPLES_400MS, 0.0f );
	m_ring3s.assign( SAMPLES_3S, 0.0f );
	m_ring400Head = 0;
	m_ring3sHead = 0;
	m_ring400Sum = 0.0;
	m_ring3sSum = 0.0;
	m_total48Samples = 0;
	m_samplesSinceBlock = 0;
	m_blockEnergies.clear();

	{
		const std::lock_guard<std::mutex> lock( m_historyMutex );
		m_shortTermHistory.clear();
	}

	m_momentary.store( NEG_INF, std::memory_order_relaxed );
	m_shortTerm.store( NEG_INF, std::memory_order_relaxed );
	m_integrated.store( NEG_INF, std::memory_order_relaxed );
	m_truePeakLinear.store( 0.0f, std::memory_order_relaxed );
}




void LoudnessMeter::process( std::span<const SampleFrame> frames )
{
	if( frames.empty() || !m_srcTo48k )
	{
		return;
	}

	// libsamplerate wants flat interleaved float; copy once into a
	// member scratch buffer (SampleFrame is not guaranteed to be a
	// plain float array at offset 0 in all builds).
	if( frames.size() * 2 > m_srcIn.size() )
	{
		m_srcIn.resize( frames.size() * 2 );
	}
	std::memcpy( m_srcIn.data(), frames.data(), frames.size() * sizeof( SampleFrame ) );

	const double ratioTo48k = 48000.0 / static_cast<double>( m_inputRate );
	const std::size_t needed48 =
		static_cast<std::size_t>( frames.size() * ratioTo48k ) + 64;
	if( needed48 * 2 > m_src48Out.size() )
	{
		m_src48Out.resize( needed48 * 2 );
	}

	SRC_DATA srcData{};
	srcData.data_in = m_srcIn.data();
	srcData.input_frames = static_cast<long>( frames.size() );
	srcData.data_out = m_src48Out.data();
	srcData.output_frames = static_cast<long>( m_src48Out.size() / 2 );
	srcData.src_ratio = ratioTo48k;

	if( src_process( m_srcTo48k, &srcData ) == 0 && srcData.output_frames_gen > 0 )
	{
		process48k( m_src48Out.data(),
			static_cast<std::size_t>( srcData.output_frames_gen ) );
	}

	// True-peak path: oversample the original input to 192 kHz.
	if( m_srcTo192k )
	{
		const double ratioTo192k = 192000.0 / static_cast<double>( m_inputRate );
		const std::size_t neededTp =
			static_cast<std::size_t>( frames.size() * ratioTo192k ) + 64;
		if( neededTp * 2 > m_srcTpOut.size() )
		{
			m_srcTpOut.resize( neededTp * 2 );
		}

		SRC_DATA tpData{};
		tpData.data_in = m_srcIn.data();
		tpData.input_frames = static_cast<long>( frames.size() );
		tpData.data_out = m_srcTpOut.data();
		tpData.output_frames = static_cast<long>( m_srcTpOut.size() / 2 );
		tpData.src_ratio = ratioTo192k;

		if( src_process( m_srcTo192k, &tpData ) == 0 )
		{
			float peak = m_truePeakLinear.load( std::memory_order_relaxed );
			const float * samples = m_srcTpOut.data();
			const std::size_t count =
				static_cast<std::size_t>( tpData.output_frames_gen ) * 2;
			for( std::size_t i = 0; i < count; ++i )
			{
				peak = std::max( peak, std::abs( samples[i] ) );
			}
			m_truePeakLinear.store( peak, std::memory_order_relaxed );
		}
	}
}




void LoudnessMeter::process48k( const float * interleaved, std::size_t frames )
{
	for( std::size_t i = 0; i < frames; ++i )
	{
		float squareSum = 0.0f;
		for( int ch = 0; ch < 2; ++ch )
		{
			const float y = m_rlbFilter[ch].process(
				m_preFilter[ch].process( interleaved[i * 2 + ch] ) );
			squareSum += y * y;
		}

		m_ring400Sum += static_cast<double>( squareSum - m_ring400[m_ring400Head] );
		m_ring400[m_ring400Head] = squareSum;
		m_ring400Head = ( m_ring400Head + 1 ) % SAMPLES_400MS;

		m_ring3sSum += static_cast<double>( squareSum - m_ring3s[m_ring3sHead] );
		m_ring3s[m_ring3sHead] = squareSum;
		m_ring3sHead = ( m_ring3sHead + 1 ) % SAMPLES_3S;

		++m_total48Samples;
		if( ++m_samplesSinceBlock >= SAMPLES_400MS / 4 )
		{
			m_samplesSinceBlock = 0;
			updateBlockValues();
		}
	}
}




void LoudnessMeter::updateBlockValues()
{
	const double total = static_cast<double>( m_total48Samples );

	const float momentary = loudnessFromMeanSquare(
		m_ring400Sum / std::min<double>( total, SAMPLES_400MS ) );
	m_momentary.store( momentary, std::memory_order_relaxed );

	const float shortTerm = loudnessFromMeanSquare(
		m_ring3sSum / std::min<double>( total, SAMPLES_3S ) );
	m_shortTerm.store( shortTerm, std::memory_order_relaxed );

	if( m_total48Samples < SAMPLES_400MS )
	{
		return;
	}

	// Gated integrated loudness (BS.1770-4): 400 ms blocks, 75% overlap
	// (this function runs every 100 ms), absolute gate at -70 LUFS,
	// then relative gate 10 LU below the absolute-gated value.
	const double blockEnergy = m_ring400Sum / static_cast<double>( SAMPLES_400MS );
	m_blockEnergies.push_back( blockEnergy );

	if( m_total48Samples >= SAMPLES_3S )
	{
		const std::lock_guard<std::mutex> lock( m_historyMutex );
		m_shortTermHistory.push_back( shortTerm );
	}

	double absSum = 0.0;
	std::size_t absCount = 0;
	for( const double energy : m_blockEnergies )
	{
		if( energy > 0.0
			&& LOUDNESS_OFFSET + 10.0 * std::log10( energy ) > -70.0 )
		{
			absSum += energy;
			++absCount;
		}
	}
	if( absCount == 0 )
	{
		m_integrated.store( NEG_INF, std::memory_order_relaxed );
		return;
	}

	const double absoluteGated =
		LOUDNESS_OFFSET + 10.0 * std::log10( absSum / static_cast<double>( absCount ) );
	const double gate = std::max( -70.0, absoluteGated - 10.0 );

	double relSum = 0.0;
	std::size_t relCount = 0;
	for( const double energy : m_blockEnergies )
	{
		if( energy > 0.0
			&& LOUDNESS_OFFSET + 10.0 * std::log10( energy ) > gate )
		{
			relSum += energy;
			++relCount;
		}
	}

	m_integrated.store( relCount > 0
		? loudnessFromMeanSquare( relSum / static_cast<double>( relCount ) )
		: static_cast<float>( absoluteGated ), std::memory_order_relaxed );
}




LoudnessMeter::Values LoudnessMeter::values() const
{
	Values v;
	v.momentary = m_momentary.load( std::memory_order_relaxed );
	v.shortTerm = m_shortTerm.load( std::memory_order_relaxed );
	v.integrated = m_integrated.load( std::memory_order_relaxed );

	const float peak = m_truePeakLinear.load( std::memory_order_relaxed );
	v.truePeakDb = peak > 0.0f
		? static_cast<float>( 20.0 * std::log10( static_cast<double>( peak ) ) )
		: NEG_INF;

	std::vector<float> history;
	{
		const std::lock_guard<std::mutex> lock( m_historyMutex );
		history = m_shortTermHistory;
	}
	// Loudness range: 95th - 10th percentile of short-term values
	// above the -70 LUFS absolute gate (nearest-rank method).
	std::vector<float> gated;
	gated.reserve( history.size() );
	for( const float value : history )
	{
		if( value > -70.0f )
		{
			gated.push_back( value );
		}
	}
	if( gated.size() >= 10 )
	{
		std::sort( gated.begin(), gated.end() );
		const auto percentile = [&gated]( double p ) {
			const std::size_t idx = static_cast<std::size_t>(
				std::ceil( p * static_cast<double>( gated.size() ) ) ) - 1;
			return gated[std::min( idx, gated.size() - 1 )];
		};
		v.loudnessRange = percentile( 0.95 ) - percentile( 0.10 );
	}

	return v;
}

} // namespace lmms
