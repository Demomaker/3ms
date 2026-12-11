/*
 * LoudnessMeterTest.cpp - tests for the BS.1770 loudness meter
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

#include <QObject>
#include <QtTest>

#include <cmath>
#include <vector>

#include "LoudnessMeter.h"

using namespace lmms;

namespace
{

// Feed a stereo sine wave (both channels, given amplitude) at the
// meter's input rate, in 512-frame blocks like the audio engine.
void feedSine( LoudnessMeter & meter, sample_rate_t rate, float amplitude,
	float freqHz, float seconds )
{
	const std::size_t totalFrames =
		static_cast<std::size_t>( rate * seconds );
	std::vector<SampleFrame> block( 512 );
	double phase = 0.0;
	const double step = 2.0 * std::acos( -1.0 ) * freqHz / rate;

	std::size_t done = 0;
	while( done < totalFrames )
	{
		const std::size_t n = std::min<std::size_t>( block.size(), totalFrames - done );
		for( std::size_t i = 0; i < n; ++i )
		{
			const float v = amplitude * static_cast<float>( std::sin( phase ) );
			block[i] = SampleFrame( v, v );
			phase += step;
		}
		meter.process( { block.data(), n } );
		done += n;
	}
}

void feedSilence( LoudnessMeter & meter, sample_rate_t rate, float seconds )
{
	feedSine( meter, rate, 0.0f, 440.0f, seconds );
}

} // namespace

class LoudnessMeterTest : public QObject
{
	Q_OBJECT
private slots:
	void silenceIsMinusInfinity()
	{
		LoudnessMeter meter;
		meter.reset( 48000 );
		feedSilence( meter, 48000, 1.0f );

		const auto v = meter.values();
		QVERIFY( !std::isfinite( v.momentary ) );
		QVERIFY( !std::isfinite( v.integrated ) );
		QVERIFY( !std::isfinite( v.truePeakDb ) );
	}

	void sineLoudnessApproximatelyKnown()
	{
		// Stereo 1 kHz sine at -20 dBFS per channel: mean square per
		// channel is 0.005, summed 0.01 -> -20 LUFS before the -0.691
		// offset and the (small, ~+0.3 dB at 1 kHz) K-weighting gain,
		// so integrated/short-term should land near -20.4 LUFS.
		LoudnessMeter meter;
		meter.reset( 48000 );
		feedSine( meter, 48000, 0.1f, 1000.0f, 4.0f );

		const auto v = meter.values();
		QVERIFY2( std::isfinite( v.shortTerm ), "short-term must be finite" );
		QVERIFY2( std::abs( v.shortTerm - (-20.4f) ) < 0.6f,
			qPrintable( QStringLiteral( "shortTerm=%1" ).arg( v.shortTerm ) ) );
		QVERIFY2( std::isfinite( v.integrated ), "integrated must be finite" );
		QVERIFY( std::abs( v.integrated - v.shortTerm ) < 1.0f );

		// True peak of a -20 dBFS sine is -20.0 dBTP (small overshoot
		// from the resampler is acceptable).
		QVERIFY( std::abs( v.truePeakDb - (-20.0f) ) < 0.5f );
	}

	void loudnessScalesWithAmplitude()
	{
		// Halving the amplitude (-6.02 dB) must drop loudness by ~6 LU.
		LoudnessMeter loud;
		loud.reset( 48000 );
		feedSine( loud, 48000, 0.4f, 1000.0f, 4.0f );

		LoudnessMeter quiet;
		quiet.reset( 48000 );
		feedSine( quiet, 48000, 0.2f, 1000.0f, 4.0f );

		const float diff = loud.values().shortTerm - quiet.values().shortTerm;
		QVERIFY2( std::abs( diff - 6.02f ) < 0.3f,
			qPrintable( QStringLiteral( "diff=%1" ).arg( diff ) ) );
	}

	void non48kRateUsesResampling()
	{
		// Same signal at 44100 must measure (nearly) the same as 48k:
		// the meter resamples internally to the 48k reference rate.
		LoudnessMeter meter;
		meter.reset( 44100 );
		feedSine( meter, 44100, 0.1f, 1000.0f, 4.0f );

		const float shortTerm = meter.values().shortTerm;
		QVERIFY2( std::isfinite( shortTerm ), "short-term must be finite" );
		QVERIFY2( std::abs( shortTerm - (-20.4f) ) < 0.6f,
			qPrintable( QStringLiteral( "shortTerm=%1" ).arg( shortTerm ) ) );
	}

	void resetClearsMeasurement()
	{
		LoudnessMeter meter;
		meter.reset( 48000 );
		feedSine( meter, 48000, 0.4f, 1000.0f, 2.0f );
		QVERIFY( std::isfinite( meter.values().integrated ) );

		meter.reset( 48000 );
		QVERIFY( !std::isfinite( meter.values().integrated ) );
		QVERIFY( !std::isfinite( meter.values().shortTerm ) );
	}
};

QTEST_GUILESS_MAIN( LoudnessMeterTest )
#include "LoudnessMeterTest.moc"
