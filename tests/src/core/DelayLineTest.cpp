/*
 * DelayLineTest.cpp
 *
 * Copyright (c) 2026 3MS contributors
 *
 * This file is part of LMMS.
 *
 * LMMS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * LMMS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with the GNU Library General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include <QObject>
#include <QtTest>

#include "DelayLine.h"

class DelayLineTest : public QObject
{
	Q_OBJECT
private slots:
	void ZeroDelayPassthrough()
	{
		using namespace lmms;
		std::vector<SampleFrame> ring;
		std::size_t pos = 0;
		std::array<SampleFrame, 4> buf = {SampleFrame(1.f, 2.f), SampleFrame(3.f, 4.f),
			SampleFrame(5.f, 6.f), SampleFrame(7.f, 8.f)};
		delayFrames( buf.data(), buf.data(), 4, ring, pos, 0 );
		QCOMPARE( buf[0][0], 1.f );
		QCOMPARE( buf[1][0], 3.f );
		QCOMPARE( buf[3][1], 8.f );
	}

	void ImpulseTiming()
	{
		using namespace lmms;
		std::vector<SampleFrame> ring;
		std::size_t pos = 0;
		// Delay of 3 across two periods of 4 frames (in-place).
		std::array<SampleFrame, 4> buf = {SampleFrame(1.f, 1.f), SampleFrame(), SampleFrame(), SampleFrame()};
		delayFrames( buf.data(), buf.data(), 4, ring, pos, 3 );
		QCOMPARE( buf[0][0], 0.f );
		QCOMPARE( buf[1][0], 0.f );
		QCOMPARE( buf[2][0], 0.f );
		QCOMPARE( buf[3][0], 1.f );

		// Next period: silence in, silence out (impulse already passed).
		buf = {SampleFrame(), SampleFrame(), SampleFrame(), SampleFrame()};
		delayFrames( buf.data(), buf.data(), 4, ring, pos, 3 );
		for( const auto & f : buf )
		{
			QCOMPARE( f[0], 0.f );
			QCOMPARE( f[1], 0.f );
		}
	}

	void CrossPeriodDelay()
	{
		using namespace lmms;
		std::vector<SampleFrame> ring;
		std::size_t pos = 0;
		// Delay of 6 with period size 4: impulse in period 1 frame 0
		// emerges in period 2 frame 2.
		std::array<SampleFrame, 4> in = {SampleFrame(1.f, 0.f), SampleFrame(), SampleFrame(), SampleFrame()};
		std::array<SampleFrame, 4> out{};
		delayFrames( in.data(), out.data(), 4, ring, pos, 6 );
		for( const auto & f : out )
		{
			QCOMPARE( f[0], 0.f );
		}
		in = {SampleFrame(), SampleFrame(), SampleFrame(), SampleFrame()};
		out = {};
		delayFrames( in.data(), out.data(), 4, ring, pos, 6 );
		QCOMPARE( out[0][0], 0.f );
		QCOMPARE( out[1][0], 0.f );
		QCOMPARE( out[2][0], 1.f );
		QCOMPARE( out[3][0], 0.f );
	}

	void LargeDelaySilence()
	{
		using namespace lmms;
		std::vector<SampleFrame> ring;
		std::size_t pos = 0;
		std::vector<SampleFrame> buf( 256, SampleFrame( 1.f, 1.f ) );
		delayFrames( buf.data(), buf.data(), 256, ring, pos, 1000 );
		// Ring starts zeroed: first period of output is silence
		// regardless of the constant input.
		for( const auto & f : buf )
		{
			QCOMPARE( f[0], 0.f );
			QCOMPARE( f[1], 0.f );
		}
		QVERIFY( ring.size() >= 1000 + 256 );
	}
};

QTEST_GUILESS_MAIN( DelayLineTest )
#include "DelayLineTest.moc"
