/*
 * LatencyTest.cpp
 *
 * Tests for EffectChain::totalLatency() (plugin delay compensation
 * reporting). Uses a DummyEffect subclass with a fixed latency.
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
#include <QDomDocument>

#include "DummyEffect.h"
#include "EffectChain.h"
#include "Engine.h"

using namespace lmms;

class LatencyStubEffect : public DummyEffect
{
public:
	LatencyStubEffect( Model * parent, const QDomElement & data, f_cnt_t latency ) :
		DummyEffect( parent, data ),
		m_latency( latency )
	{
	}

	f_cnt_t latency() const override { return m_latency; }

private:
	f_cnt_t m_latency;
};

class LatencyTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init( true );
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void EmptyChain()
	{
		EffectChain chain( nullptr );
		QCOMPARE( chain.totalLatency(), static_cast<f_cnt_t>( 0 ) );
	}

	void SumsEnabledEffects()
	{
		QDomDocument doc;
		auto el = doc.createElement( "effect" );

		EffectChain chain( nullptr );
		auto * a = new LatencyStubEffect( &chain, el, 100 );
		auto * b = new LatencyStubEffect( &chain, el, 250 );
		chain.appendEffect( a );
		chain.appendEffect( b );

		QCOMPARE( chain.totalLatency(), static_cast<f_cnt_t>( 350 ) );

		// Disabled effects contribute nothing (bypassed in the chain).
		b->setEnabled( false );
		QCOMPARE( chain.totalLatency(), static_cast<f_cnt_t>( 100 ) );

		b->setEnabled( true );
		QCOMPARE( chain.totalLatency(), static_cast<f_cnt_t>( 350 ) );
	}
};

QTEST_GUILESS_MAIN( LatencyTest )
#include "LatencyTest.moc"
