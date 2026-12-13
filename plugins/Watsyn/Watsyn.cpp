/*
 * Watsyn.cpp - a 4-oscillator modulating wavetable synth
 *
 * Copyright (c) 2014 Vesa Kivimäki <contact/dot/diizy/at/nbl/dot/fi>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QDomElement>
#include <QGroupBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include "Watsyn.h"
#include "base64.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "PixmapButton.h"
#include "Song.h"
#include "lmms_math.h"

#include "embed.h"
#include "plugin_export.h"

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT watsyn_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"Watsyn",
	QT_TRANSLATE_NOOP( "PluginBrowser",
				"4-oscillator modulatable wavetable synth" ),
	"Vesa Kivimäki <contact/dot/diizy/at/nbl/dot/fi>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	nullptr,
	nullptr,
} ;

}




WatsynObject::WatsynObject( float * _A1wave, float * _A2wave,
					float * _B1wave, float * _B2wave,
					int _amod, int _bmod, const sample_rate_t _samplerate, NotePlayHandle * _nph, f_cnt_t _frames,
					WatsynInstrument * _w ) :
				m_amod( _amod ),
				m_bmod( _bmod ),
				m_samplerate( _samplerate ),
				m_nph( _nph ),
				m_fpp( _frames ),
				m_parent( _w )
{
	m_abuf = new SampleFrame[_frames];
	m_bbuf = new SampleFrame[_frames];

	m_lphase[A1_OSC] = 0.0f;
	m_lphase[A2_OSC] = 0.0f;
	m_lphase[B1_OSC] = 0.0f;
	m_lphase[B2_OSC] = 0.0f;

	m_rphase[A1_OSC] = 0.0f;
	m_rphase[A2_OSC] = 0.0f;
	m_rphase[B1_OSC] = 0.0f;
	m_rphase[B2_OSC] = 0.0f;

	// copy wavegraphs to the synth object to prevent race conditions

	memcpy( &m_A1wave, _A1wave, sizeof( m_A1wave ) );
	memcpy( &m_A2wave, _A2wave, sizeof( m_A2wave ) );
	memcpy( &m_B1wave, _B1wave, sizeof( m_B1wave ) );
	memcpy( &m_B2wave, _B2wave, sizeof( m_B2wave ) );
}



WatsynObject::~WatsynObject()
{
	delete[] m_abuf;
	delete[] m_bbuf;
}


void WatsynObject::renderOutput( f_cnt_t _frames )
{
	if( m_abuf == nullptr )
		m_abuf = new SampleFrame[m_fpp];
	if( m_bbuf == nullptr )
		m_bbuf = new SampleFrame[m_fpp];

	for( f_cnt_t frame = 0; frame < _frames; frame++ )
	{
		// put phases of 1-series oscs into variables because phase modulation might happen
		float A1_lphase = m_lphase[A1_OSC];
		float A1_rphase = m_rphase[A1_OSC];
		float B1_lphase = m_lphase[B1_OSC];
		float B1_rphase = m_rphase[B1_OSC];

		/////////////   A-series   /////////////////

		// A2
		sample_t A2_L = m_parent->m_lvol[A2_OSC] * std::lerp(
			m_A2wave[static_cast<int>(m_lphase[A2_OSC])],
			m_A2wave[static_cast<int>(m_lphase[A2_OSC] + 1) % WAVELEN],
			fraction(m_lphase[A2_OSC])
		);
		sample_t A2_R = m_parent->m_rvol[A2_OSC] * std::lerp(
			m_A2wave[static_cast<int>(m_rphase[A2_OSC])],
			m_A2wave[static_cast<int>(m_rphase[A2_OSC] + 1) % WAVELEN],
			fraction(m_rphase[A2_OSC])
		);

		// if phase mod, add to phases
		if( m_amod == MOD_PM )
		{
			A1_lphase = std::fmod(A1_lphase + A2_L * PMOD_AMT, WAVELEN);
			if( A1_lphase < 0 ) A1_lphase += WAVELEN;
			A1_rphase = std::fmod(A1_rphase + A2_R * PMOD_AMT, WAVELEN);
			if( A1_rphase < 0 ) A1_rphase += WAVELEN;
		}
		// A1
		sample_t A1_L = m_parent->m_lvol[A1_OSC] * std::lerp(
			m_A1wave[static_cast<int>(A1_lphase)],
			m_A1wave[static_cast<int>(A1_lphase + 1) % WAVELEN],
			fraction(A1_lphase)
		);
		sample_t A1_R = m_parent->m_rvol[A1_OSC] * std::lerp(
			m_A1wave[static_cast<int>(A1_rphase)],
			m_A1wave[static_cast<int>(A1_rphase + 1) % WAVELEN],
			fraction(A1_rphase)
		);

		/////////////   B-series   /////////////////

		// B2
		sample_t B2_L = m_parent->m_lvol[B2_OSC] * std::lerp(
			m_B2wave[static_cast<int>(m_lphase[B2_OSC])],
			m_B2wave[static_cast<int>(m_lphase[B2_OSC] + 1) % WAVELEN],
			fraction(m_lphase[B2_OSC])
		);
		sample_t B2_R = m_parent->m_rvol[B2_OSC] * std::lerp(
			m_B2wave[static_cast<int>(m_rphase[B2_OSC])],
			m_B2wave[static_cast<int>(m_rphase[B2_OSC] + 1) % WAVELEN],
			fraction(m_rphase[B2_OSC])
		);

		// if crosstalk active, add a1
		const float xt = m_parent->m_xtalk.value();
		if( xt > 0.0 )
		{
			B2_L += ( A1_L * xt ) * 0.01f;
			B2_R += ( A1_R * xt ) * 0.01f;
		}

		// if phase mod, add to phases
		if( m_bmod == MOD_PM )
		{
			B1_lphase = std::fmod(B1_lphase + B2_L * PMOD_AMT, WAVELEN);
			if( B1_lphase < 0 ) B1_lphase += WAVELEN;
			B1_rphase = std::fmod(B1_rphase + B2_R * PMOD_AMT, WAVELEN);
			if( B1_rphase < 0 ) B1_rphase += WAVELEN;
		}
		// B1
		sample_t B1_L = m_parent->m_lvol[B1_OSC] * std::lerp(
			m_B1wave[static_cast<int>(B1_lphase) % WAVELEN],
			m_B1wave[static_cast<int>(B1_lphase + 1) % WAVELEN],
			fraction(B1_lphase)
		);
		sample_t B1_R = m_parent->m_rvol[B1_OSC] * std::lerp(
			m_B1wave[static_cast<int>(B1_rphase) % WAVELEN],
			m_B1wave[static_cast<int>(B1_rphase + 1) % WAVELEN],
			fraction(B1_rphase)
		);


		// A-series modulation)
		switch( m_amod )
		{
			case MOD_MIX:
				A1_L = ( A1_L + A2_L ) / 2.0;
				A1_R = ( A1_R + A2_R ) / 2.0;
				break;
			case MOD_AM:
				A1_L *= qMax( 0.0f, A2_L + 1.0f );
				A1_R *= qMax( 0.0f, A2_R + 1.0f );
				break;
			case MOD_RM:
				A1_L *= A2_L;
				A1_R *= A2_R;
				break;
		}
		m_abuf[frame][0] = A1_L;
		m_abuf[frame][1] = A1_R;

		// B-series modulation (other than phase mod)
		switch( m_bmod )
		{
			case MOD_MIX:
				B1_L = ( B1_L + B2_L ) / 2.0;
				B1_R = ( B1_R + B2_R ) / 2.0;
				break;
			case MOD_AM:
				B1_L *= qMax( 0.0f, B2_L + 1.0f );
				B1_R *= qMax( 0.0f, B2_R + 1.0f );
				break;
			case MOD_RM:
				B1_L *= B2_L;
				B1_R *= B2_R;
				break;
		}
		m_bbuf[frame][0] = B1_L;
		m_bbuf[frame][1] = B1_R;

		// update phases
		for( int i = 0; i < NUM_OSCS; i++ )
		{
			m_lphase[i] += ( static_cast<float>( WAVELEN ) / ( m_samplerate / ( m_nph->frequency() * m_parent->m_lfreq[i] ) ) );
			m_lphase[i] = std::fmod(m_lphase[i], WAVELEN);
			m_rphase[i] += ( static_cast<float>( WAVELEN ) / ( m_samplerate / ( m_nph->frequency() * m_parent->m_rfreq[i] ) ) );
			m_rphase[i] = std::fmod(m_rphase[i], WAVELEN);
		}
	}

}



WatsynInstrument::WatsynInstrument( InstrumentTrack * _instrument_track ) :
		Instrument( _instrument_track, &watsyn_plugin_descriptor ),

		a1_vol( 100.0f, 0.0f, 200.0f, 0.1f, this, tr( "Volume A1" ) ),
		a2_vol( 100.0f, 0.0f, 200.0f, 0.1f, this, tr( "Volume A2" ) ),
		b1_vol( 100.0f, 0.0f, 200.0f, 0.1f, this, tr( "Volume B1" ) ),
		b2_vol( 100.0f, 0.0f, 200.0f, 0.1f, this, tr( "Volume B2" ) ),

		a1_pan( 0.0f, -100.0f, 100.0f, 0.1f, this, tr( "Panning A1" ) ),
		a2_pan( 0.0f, -100.0f, 100.0f, 0.1f, this, tr( "Panning A2" ) ),
		b1_pan( 0.0f, -100.0f, 100.0f, 0.1f, this, tr( "Panning B1" ) ),
		b2_pan( 0.0f, -100.0f, 100.0f, 0.1f, this, tr( "Panning B2" ) ),

		a1_mult( 8.0f, 1.0, 24.0, 1.0, this, tr( "Freq. multiplier A1" ) ),
		a2_mult( 8.0f, 1.0, 24.0, 1.0, this, tr( "Freq. multiplier A2" ) ),
		b1_mult( 8.0f, 1.0, 24.0, 1.0, this, tr( "Freq. multiplier B1" ) ),
		b2_mult( 8.0f, 1.0, 24.0, 1.0, this, tr( "Freq. multiplier B2" ) ),

		a1_ltune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Left detune A1" ) ),
		a2_ltune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Left detune A2" ) ),
		b1_ltune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Left detune B1" ) ),
		b2_ltune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Left detune B2" ) ),

		a1_rtune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Right detune A1" ) ),
		a2_rtune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Right detune A2" ) ),
		b1_rtune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Right detune B1" ) ),
		b2_rtune( 0.0f, -600.0f, 600.0f, 1.0f, this, tr( "Right detune B2" ) ),

		a1_graph( -1.0f, 1.0f, GRAPHLEN, this ),
		a2_graph( -1.0f, 1.0f, GRAPHLEN, this ),
		b1_graph( -1.0f, 1.0f, GRAPHLEN, this ),
		b2_graph( -1.0f, 1.0f, GRAPHLEN, this ),

		m_abmix( 0.0f, -100.0f, 100.0f, 0.1f, this, tr( "A-B Mix" ) ),
		m_envAmt( 0.0f, -200.0f, 200.0f, 1.0f, this, tr( "A-B Mix envelope amount" ) ),

		m_envAtt( 0.0f, 0.0f, 2000.0f, 1.0f, 2000.0f, this, tr( "A-B Mix envelope attack" ) ),
		m_envHold( 0.0f, 0.0f, 2000.0f, 1.0f, 2000.0f, this, tr( "A-B Mix envelope hold" ) ),
		m_envDec( 0.0f, 0.0f, 2000.0f, 1.0f, 2000.0f, this, tr( "A-B Mix envelope decay" ) ),

		m_xtalk( 0.0f, 0.0f, 100.0f, 0.1f, this, tr( "A1-B2 Crosstalk" ) ),

		m_amod( 0, 0, 3, this, tr( "A2-A1 modulation" ) ),
		m_bmod( 0, 0, 3, this, tr( "B2-B1 modulation" ) ),

		m_selectedGraph( 0, 0, 3, this, tr( "Selected graph" ) )
{
	connect( &a1_vol, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &a2_vol, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &b1_vol, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &b2_vol, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );

	connect( &a1_pan, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &a2_pan, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &b1_pan, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );
	connect( &b2_pan, SIGNAL( dataChanged() ), this, SLOT( updateVolumes() ) );

	connect( &a1_mult, SIGNAL( dataChanged() ), this, SLOT( updateFreqA1() ) );
	connect( &a2_mult, SIGNAL( dataChanged() ), this, SLOT( updateFreqA2() ) );
	connect( &b1_mult, SIGNAL( dataChanged() ), this, SLOT( updateFreqB1() ) );
	connect( &b2_mult, SIGNAL( dataChanged() ), this, SLOT( updateFreqB2() ) );

	connect( &a1_ltune, SIGNAL( dataChanged() ), this, SLOT( updateFreqA1() ) );
	connect( &a2_ltune, SIGNAL( dataChanged() ), this, SLOT( updateFreqA2() ) );
	connect( &b1_ltune, SIGNAL( dataChanged() ), this, SLOT( updateFreqB1() ) );
	connect( &b2_ltune, SIGNAL( dataChanged() ), this, SLOT( updateFreqB2() ) );

	connect( &a1_rtune, SIGNAL( dataChanged() ), this, SLOT( updateFreqA1() ) );
	connect( &a2_rtune, SIGNAL( dataChanged() ), this, SLOT( updateFreqA2() ) );
	connect( &b1_rtune, SIGNAL( dataChanged() ), this, SLOT( updateFreqB1() ) );
	connect( &b2_rtune, SIGNAL( dataChanged() ), this, SLOT( updateFreqB2() ) );
	
	connect( &a1_graph, SIGNAL( samplesChanged( int, int ) ), this, SLOT( updateWaveA1() ) );
	connect( &a2_graph, SIGNAL( samplesChanged( int, int ) ), this, SLOT( updateWaveA2() ) );
	connect( &b1_graph, SIGNAL( samplesChanged( int, int ) ), this, SLOT( updateWaveB1() ) );
	connect( &b2_graph, SIGNAL( samplesChanged( int, int ) ), this, SLOT( updateWaveB2() ) );

	a1_graph.setWaveToSine();
	a2_graph.setWaveToSine();
	b1_graph.setWaveToSine();
	b2_graph.setWaveToSine();

	updateVolumes();
	updateFreqA1();
	updateFreqA2();
	updateFreqB1();
	updateFreqB2();
	updateWaveA1();
	updateWaveA2();
	updateWaveB1();
	updateWaveB2();
}


void WatsynInstrument::playNote( NotePlayHandle * _n,
						SampleFrame* _working_buffer )
{
	if (!_n->m_pluginData)
	{
		auto w = new WatsynObject(&A1_wave[0], &A2_wave[0], &B1_wave[0], &B2_wave[0], m_amod.value(), m_bmod.value(),
			Engine::audioEngine()->outputSampleRate(), _n, Engine::audioEngine()->framesPerPeriod(), this);

		_n->m_pluginData = w;
	}

	const f_cnt_t frames = _n->framesLeftForCurrentPeriod();
	const f_cnt_t offset = _n->noteOffset();
	SampleFrame* buffer = _working_buffer + offset;

	auto w = static_cast<WatsynObject*>(_n->m_pluginData);

	SampleFrame* abuf = w->abuf();
	SampleFrame* bbuf = w->bbuf();

	w-> renderOutput( frames );

	// envelope parameters
	const float envAmt = m_envAmt.value();
	const float envAtt = ( m_envAtt.value() * w->samplerate() ) / 1000.0f;
	const float envHold = ( m_envHold.value() * w->samplerate() ) / 1000.0f;
	const float envDec = ( m_envDec.value() * w->samplerate() ) / 1000.0f;
	const float envLen = envAtt + envDec + envHold;
	const auto tfp_ = static_cast<float>(_n->totalFramesPlayed());

	// if sample-exact is enabled, use sample-exact calculations...
	// disabled pending proper implementation of sample-exactness
/*	if( engine::audioEngine()->currentQualitySettings().sampleExactControllers )
	{
		for( f_cnt_t f=0; f < frames; f++ )
		{
			const float tfp = tfp_ + f;
			// handle mixing envelope
			float mixvalue = m_abmix.value( f );
			if( envAmt != 0.0f && tfp < envLen )
			{
				if( tfp < envAtt )
				{
					mixvalue = qBound( -100.0f, mixvalue + ( tfp / envAtt * envAmt ), 100.0f );
				}
				else if ( tfp >= envAtt && tfp < envAtt + envHold )
				{
					mixvalue = qBound( -100.0f, mixvalue + envAmt, 100.0f );
				}
				else
				{
					mixvalue = qBound( -100.0f, mixvalue + envAmt - ( ( tfp - ( envAtt + envHold ) ) / envDec * envAmt ), 100.0f );
				}
			}
			// get knob values in sample-exact way
			const float bmix = ( ( mixvalue + 100.0 ) / 200.0 );
			const float amix = 1.0 - bmix;

			// mix a/b streams according to mixing knob
			_working_buffer[f][0] = ( abuf[f][0] * amix ) +
									( bbuf[f][0] * bmix );
			_working_buffer[f][1] = ( abuf[f][1] * amix ) +
									( bbuf[f][1] * bmix );
		}
	}
	else*/ 
	
	// if sample-exact is not enabled, use simpler calculations:
	// if mix envelope is active, and we haven't gone past the envelope end, use envelope-aware calculation...
	if( envAmt != 0.0f && tfp_ < envLen )
	{
		const float mixvalue_ = m_abmix.value();
		for( f_cnt_t f=0; f < frames; f++ )
		{
			float mixvalue = mixvalue_;
			const float tfp = tfp_ + f;
			// handle mixing envelope
			if( tfp < envAtt )
			{
				mixvalue = qBound( -100.0f, mixvalue + ( tfp / envAtt * envAmt ), 100.0f );
			}
			else if ( tfp >= envAtt && tfp < envAtt + envHold )
			{
				mixvalue = qBound( -100.0f, mixvalue + envAmt, 100.0f );
			}
			else
			{
				mixvalue = qBound( -100.0f, mixvalue + envAmt - ( ( tfp - ( envAtt + envHold ) ) / envDec * envAmt ), 100.0f );
			}

			// get knob values
			const float bmix = ( ( mixvalue + 100.0 ) / 200.0 );
			const float amix = 1.0 - bmix;

			// mix a/b streams according to mixing knob
			buffer[f][0] = ( abuf[f][0] * amix ) +
									( bbuf[f][0] * bmix );
			buffer[f][1] = ( abuf[f][1] * amix ) +
									( bbuf[f][1] * bmix );
		}
	}

	// ... mix envelope is inactive or we've past the end of envelope, so use a faster calculation to save cpu
	else
	{
		// get knob values
		const float bmix = ( ( m_abmix.value() + 100.0 ) / 200.0 );
		const float amix = 1.0 - bmix;
		for( f_cnt_t f=0; f < frames; f++ )
		{
			// mix a/b streams according to mixing knob
			buffer[f][0] = ( abuf[f][0] * amix ) +
									( bbuf[f][0] * bmix );
			buffer[f][1] = ( abuf[f][1] * amix ) +
									( bbuf[f][1] * bmix );
		}
	}

	applyRelease( _working_buffer, _n );
}


void WatsynInstrument::deleteNotePluginData( NotePlayHandle * _n )
{
	delete static_cast<WatsynObject *>( _n->m_pluginData );
}


void WatsynInstrument::saveSettings( QDomDocument & _doc,
							QDomElement & _this )
{
	a1_vol.saveSettings( _doc, _this, "a1_vol" );
	a2_vol.saveSettings( _doc, _this, "a2_vol" );
	b1_vol.saveSettings( _doc, _this, "b1_vol" );
	b2_vol.saveSettings( _doc, _this, "b2_vol" );

	a1_pan.saveSettings( _doc, _this, "a1_pan" );
	a2_pan.saveSettings( _doc, _this, "a2_pan" );
	b1_pan.saveSettings( _doc, _this, "b1_pan" );
	b2_pan.saveSettings( _doc, _this, "b2_pan" );

	a1_mult.saveSettings( _doc, _this, "a1_mult" );
	a2_mult.saveSettings( _doc, _this, "a2_mult" );
	b1_mult.saveSettings( _doc, _this, "b1_mult" );
	b2_mult.saveSettings( _doc, _this, "b2_mult" );

	a1_ltune.saveSettings( _doc, _this, "a1_ltune" );
	a2_ltune.saveSettings( _doc, _this, "a2_ltune" );
	b1_ltune.saveSettings( _doc, _this, "b1_ltune" );
	b2_ltune.saveSettings( _doc, _this, "b2_ltune" );

	a1_rtune.saveSettings( _doc, _this, "a1_rtune" );
	a2_rtune.saveSettings( _doc, _this, "a2_rtune" );
	b1_rtune.saveSettings( _doc, _this, "b1_rtune" );
	b2_rtune.saveSettings( _doc, _this, "b2_rtune" );

	// save graphs
	QString sampleString;

	base64::encode( (const char *)a1_graph.samples(), a1_graph.length() * sizeof(float), sampleString );
	_this.setAttribute( "a1_wave", sampleString );
	base64::encode( (const char *)a2_graph.samples(), a2_graph.length() * sizeof(float), sampleString );
	_this.setAttribute( "a2_wave", sampleString );
	base64::encode( (const char *)b1_graph.samples(), b1_graph.length() * sizeof(float), sampleString );
	_this.setAttribute( "b1_wave", sampleString );
	base64::encode( (const char *)b2_graph.samples(), b2_graph.length() * sizeof(float), sampleString );
	_this.setAttribute( "b2_wave", sampleString );

	m_abmix.saveSettings( _doc, _this, "abmix" );
	m_envAmt.saveSettings( _doc, _this, "envAmt" );
	m_envAtt.saveSettings( _doc, _this, "envAtt" );
	m_envHold.saveSettings( _doc, _this, "envHold" );
	m_envDec.saveSettings( _doc, _this, "envDec" );

	m_xtalk.saveSettings( _doc, _this, "xtalk" );

	m_amod.saveSettings( _doc, _this, "amod" );
	m_bmod.saveSettings( _doc, _this, "bmod" );
/*	m_selectedGraph.saveSettings( _doc, _this, "selgraph" );*/
}


void WatsynInstrument::loadSettings( const QDomElement & _this )
{
	a1_vol.loadSettings( _this, "a1_vol" );
	a2_vol.loadSettings( _this, "a2_vol" );
	b1_vol.loadSettings( _this, "b1_vol" );
	b2_vol.loadSettings( _this, "b2_vol" );

	a1_pan.loadSettings( _this, "a1_pan" );
	a2_pan.loadSettings( _this, "a2_pan" );
	b1_pan.loadSettings( _this, "b1_pan" );
	b2_pan.loadSettings( _this, "b2_pan" );

	a1_mult.loadSettings( _this, "a1_mult" );
	a2_mult.loadSettings( _this, "a2_mult" );
	b1_mult.loadSettings( _this, "b1_mult" );
	b2_mult.loadSettings( _this, "b2_mult" );

	a1_ltune.loadSettings( _this, "a1_ltune" );
	a2_ltune.loadSettings( _this, "a2_ltune" );
	b1_ltune.loadSettings( _this, "b1_ltune" );
	b2_ltune.loadSettings( _this, "b2_ltune" );

	a1_rtune.loadSettings( _this, "a1_rtune" );
	a2_rtune.loadSettings( _this, "a2_rtune" );
	b1_rtune.loadSettings( _this, "b1_rtune" );
	b2_rtune.loadSettings( _this, "b2_rtune" );

	// load graphs
	int size = 0;
	char * dst = 0;

	base64::decode( _this.attribute( "a1_wave"), &dst, &size );
	a1_graph.setSamples( (float*) dst );
	base64::decode( _this.attribute( "a2_wave"), &dst, &size );
	a2_graph.setSamples( (float*) dst );
	base64::decode( _this.attribute( "b1_wave"), &dst, &size );
	b1_graph.setSamples( (float*) dst );
	base64::decode( _this.attribute( "b2_wave"), &dst, &size );
	b2_graph.setSamples( (float*) dst );

	delete[] dst;

	m_abmix.loadSettings( _this, "abmix" );

	m_envAmt.loadSettings( _this, "envAmt" );
	m_envAtt.loadSettings( _this, "envAtt" );
	m_envHold.loadSettings( _this, "envHold" );
	m_envDec.loadSettings( _this, "envDec" );

	m_xtalk.loadSettings( _this, "xtalk" );

	m_amod.loadSettings( _this, "amod" );
	m_bmod.loadSettings( _this, "bmod" );
/*	m_selectedGraph.loadSettings( _this, "selgraph" );*/
}


QString WatsynInstrument::nodeName() const
{
	return( watsyn_plugin_descriptor.name );
}


gui::PluginView* WatsynInstrument::instantiateView( QWidget * _parent )
{
	return( new gui::WatsynView( this, _parent ) );
}


void WatsynInstrument::updateVolumes()
{
	m_lvol[A1_OSC] = leftCh( a1_vol.value(), a1_pan.value() );
	m_rvol[A1_OSC] = rightCh( a1_vol.value(), a1_pan.value() );

	m_lvol[A2_OSC] = leftCh( a2_vol.value(), a2_pan.value() );
	m_rvol[A2_OSC] = rightCh( a2_vol.value(), a2_pan.value() );

	m_lvol[B1_OSC] = leftCh( b1_vol.value(), b1_pan.value() );
	m_rvol[B1_OSC] = rightCh( b1_vol.value(), b1_pan.value() );

	m_lvol[B2_OSC] = leftCh( b2_vol.value(), b2_pan.value() );
	m_rvol[B2_OSC] = rightCh( b2_vol.value(), b2_pan.value() );
}


void WatsynInstrument::updateFreqA1()
{
	// calculate frequencies
	m_lfreq[A1_OSC] = (a1_mult.value() / 8) * std::exp2(a1_ltune.value() / 1200);
	m_rfreq[A1_OSC] = (a1_mult.value() / 8) * std::exp2(a1_rtune.value() / 1200);
}


void WatsynInstrument::updateFreqA2()
{
	// calculate frequencies
	m_lfreq[A2_OSC] = (a2_mult.value() / 8) * std::exp2(a2_ltune.value() / 1200);
	m_rfreq[A2_OSC] = (a2_mult.value() / 8) * std::exp2(a2_rtune.value() / 1200);
}


void WatsynInstrument::updateFreqB1()
{
	// calculate frequencies
	m_lfreq[B1_OSC] = (b1_mult.value() / 8) * std::exp2(b1_ltune.value() / 1200);
	m_rfreq[B1_OSC] = (b1_mult.value() / 8) * std::exp2(b1_rtune.value() / 1200);
}


void WatsynInstrument::updateFreqB2()
{
	// calculate frequencies
	m_lfreq[B2_OSC] = (b2_mult.value() / 8) * std::exp2(b2_ltune.value() / 1200);
	m_rfreq[B2_OSC] = (b2_mult.value() / 8) * std::exp2(b2_rtune.value() / 1200);	
}


void WatsynInstrument::updateWaveA1()
{
	// do sinc+oversampling on the wavetables to improve quality
	srccpy( &A1_wave[0], const_cast<float*>( a1_graph.samples() ) );
}


void WatsynInstrument::updateWaveA2()
{
	// do sinc+oversampling on the wavetables to improve quality
	srccpy( &A2_wave[0], const_cast<float*>( a2_graph.samples() ) );
}


void WatsynInstrument::updateWaveB1()
{
	// do sinc+oversampling on the wavetables to improve quality
	srccpy( &B1_wave[0], const_cast<float*>( b1_graph.samples() ) );
}


void WatsynInstrument::updateWaveB2()
{
	// do sinc+oversampling on the wavetables to improve quality
	srccpy( &B2_wave[0], const_cast<float*>( b2_graph.samples() ) );
}


namespace gui
{


WatsynView::WatsynView( Instrument * _instrument,
					QWidget * _parent ) :
	InstrumentView( _instrument, _parent )
{
	setAutoFillBackground( true );

	auto makeButton = [this]( const char * active, const char * inactive, const char * tip ) {
		auto * btn = new PixmapButton( this, nullptr );
		btn->setActiveGraphic( PLUGIN_NAME::getIconPixmap( active ) );
		btn->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( inactive ) );
		btn->setToolTip( tr( tip ) );
		return btn;
	};
	auto makeKnob = [this]( const char * label, const char * hint, const char * unit, const char * objName ) -> Knob* {
		auto * knob = new Knob( KnobType::Bright26, tr( label ), this, Knob::LabelRendering::LegacyFixedFontSize );
		knob->setHintText( tr( hint ), tr( unit ) );
		knob->setObjectName( objName );
		return knob;
	};
	auto makeVolKnob = [this]( const char * objName ) -> VolumeKnob* {
		auto * knob = new VolumeKnob( KnobType::Bright26, tr( "VOL" ), this, Knob::LabelRendering::LegacyFixedFontSize );
		knob->setHintText( tr( "Volume" ), "%" );
		knob->setObjectName( objName );
		return knob;
	};
	auto makeEnvKnob = [this]( const char * label, const char * hint ) -> TempoSyncKnob* {
		auto * knob = new TempoSyncKnob( KnobType::Bright26, tr( label ), this, Knob::LabelRendering::LegacyFixedFontSize );
		knob->setHintText( tr( hint ), " ms" );
		knob->setObjectName( "mixenvKnob" );
		return knob;
	};

	auto * mainLayout = new QVBoxLayout( this );
	mainLayout->setContentsMargins( 10, 10, 10, 10 );
	mainLayout->setSpacing( 10 );

	auto oscRow = [this, &mainLayout, &makeKnob, &makeVolKnob]( const QString & title,
		VolumeKnob *& volKnob, Knob *& panKnob, Knob *& multKnob, Knob *& ltuneKnob, Knob *& rtuneKnob, const char * objName ) {
		auto * grp = new QGroupBox( title, this );
		auto * row = new QHBoxLayout( grp );
		row->setSpacing( 10 );
		volKnob = makeVolKnob( objName );
		panKnob = makeKnob( "PAN", "Panning", "", objName );
		multKnob = makeKnob( "MULT", "Freq. multiplier", "/8", objName );
		ltuneKnob = makeKnob( "L TUNE", "Left detune", " cents", objName );
		rtuneKnob = makeKnob( "R TUNE", "Right detune", " cents", objName );
		for( auto * k : { static_cast<Knob*>(volKnob), panKnob, multKnob, ltuneKnob, rtuneKnob } )
		{
			row->addWidget( k );
		}
		row->addStretch( 1 );
		mainLayout->addWidget( grp );
	};
	VolumeKnob * a1v = nullptr; Knob * a1p = nullptr; Knob * a1m = nullptr; Knob * a1l = nullptr; Knob * a1r = nullptr;
	VolumeKnob * a2v = nullptr; Knob * a2p = nullptr; Knob * a2m = nullptr; Knob * a2l = nullptr; Knob * a2r = nullptr;
	VolumeKnob * b1v = nullptr; Knob * b1p = nullptr; Knob * b1m = nullptr; Knob * b1l = nullptr; Knob * b1r = nullptr;
	VolumeKnob * b2v = nullptr; Knob * b2p = nullptr; Knob * b2m = nullptr; Knob * b2l = nullptr; Knob * b2r = nullptr;
	oscRow( tr( "Oscillator A1" ), a1v, a1p, a1m, a1l, a1r, "aKnob" );
	oscRow( tr( "Oscillator A2" ), a2v, a2p, a2m, a2l, a2r, "aKnob" );
	oscRow( tr( "Oscillator B1" ), b1v, b1p, b1m, b1l, b1r, "bKnob" );
	oscRow( tr( "Oscillator B2" ), b2v, b2p, b2m, b2l, b2r, "bKnob" );
	a1_volKnob = a1v; a1_panKnob = a1p; a1_multKnob = a1m; a1_ltuneKnob = a1l; a1_rtuneKnob = a1r;
	a2_volKnob = a2v; a2_panKnob = a2p; a2_multKnob = a2m; a2_ltuneKnob = a2l; a2_rtuneKnob = a2r;
	b1_volKnob = b1v; b1_panKnob = b1p; b1_multKnob = b1m; b1_ltuneKnob = b1l; b1_rtuneKnob = b1r;
	b2_volKnob = b2v; b2_panKnob = b2p; b2_multKnob = b2m; b2_ltuneKnob = b2l; b2_rtuneKnob = b2r;

	m_abmixKnob = makeKnob( "AB MIX", "A-B Mix", "", "mixKnob" );
	m_envAmtKnob = makeKnob( "ENV AMT", "Mix envelope amount", "", "mixenvKnob" );
	m_envAttKnob = makeEnvKnob( "ATTACK", "Mix envelope attack" );
	m_envHoldKnob = makeEnvKnob( "HOLD", "Mix envelope hold" );
	m_envDecKnob = makeEnvKnob( "DECAY", "Mix envelope decay" );
	m_xtalkKnob = makeKnob( "XTALK", "Crosstalk", "", "xtalkKnob" );

	auto * mixGroup = new QGroupBox( tr( "Mix" ), this );
	auto * mixRow = new QHBoxLayout( mixGroup );
	mixRow->setSpacing( 10 );
	for( auto * k : { m_abmixKnob, m_envAmtKnob, static_cast<Knob*>(m_envAttKnob), static_cast<Knob*>(m_envHoldKnob), static_cast<Knob*>(m_envDecKnob), m_xtalkKnob } )
	{
		mixRow->addWidget( k );
	}
	mixRow->addStretch( 1 );
	mainLayout->addWidget( mixGroup );

	// graph select buttons
	auto * a1_selectButton = makeButton( "a1_active", "a1_inactive", "Select oscillator A1" );
	auto * a2_selectButton = makeButton( "a2_active", "a2_inactive", "Select oscillator A2" );
	auto * b1_selectButton = makeButton( "b1_active", "b1_inactive", "Select oscillator B1" );
	auto * b2_selectButton = makeButton( "b2_active", "b2_inactive", "Select oscillator B2" );

	m_selectedGraphGroup = new AutomatableButtonGroup( this );
	m_selectedGraphGroup->addButton( a1_selectButton );
	m_selectedGraphGroup->addButton( a2_selectButton );
	m_selectedGraphGroup->addButton( b1_selectButton );
	m_selectedGraphGroup->addButton( b2_selectButton );
	auto w = castModel<WatsynInstrument>();
	m_selectedGraphGroup->setModel( &w->m_selectedGraph );

	// A-modulation button group
	auto * amod_mixButton = makeButton( "amix_active", "amix_inactive", "Mix output of A2 to A1" );
	auto * amod_amButton = makeButton( "aam_active", "aam_inactive", "Modulate amplitude of A1 by output of A2" );
	auto * amod_rmButton = makeButton( "arm_active", "arm_inactive", "Ring modulate A1 and A2" );
	auto * amod_pmButton = makeButton( "apm_active", "apm_inactive", "Modulate phase of A1 by output of A2" );

	m_aModGroup = new AutomatableButtonGroup( this );
	m_aModGroup->addButton( amod_mixButton );
	m_aModGroup->addButton( amod_amButton );
	m_aModGroup->addButton( amod_rmButton );
	m_aModGroup->addButton( amod_pmButton );

	// B-modulation button group
	auto * bmod_mixButton = makeButton( "bmix_active", "bmix_inactive", "Mix output of B2 to B1" );
	auto * bmod_amButton = makeButton( "bam_active", "bam_inactive", "Modulate amplitude of B1 by output of B2" );
	auto * bmod_rmButton = makeButton( "brm_active", "brm_inactive", "Ring modulate B1 and B2" );
	auto * bmod_pmButton = makeButton( "bpm_active", "bpm_inactive", "Modulate phase of B1 by output of B2" );

	m_bModGroup = new AutomatableButtonGroup( this );
	m_bModGroup->addButton( bmod_mixButton );
	m_bModGroup->addButton( bmod_amButton );
	m_bModGroup->addButton( bmod_rmButton );
	m_bModGroup->addButton( bmod_pmButton );

	// graph widgets (stacked; updateLayout() shows the selected one)
	QPalette pal;
	pal.setBrush( backgroundRole(), PLUGIN_NAME::getIconPixmap("wavegraph") );

	auto makeGraph = [this, &pal]( const QColor & color ) {
		auto * g = new Graph( this, Graph::Style::Linear, 224, 105 );
		g->setMinimumSize( 224, 105 );
		g->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Expanding );
		g->setAutoFillBackground( true );
		g->setGraphColor( color );
		g->setToolTip(tr("Draw your own waveform here by dragging your mouse on this graph."));
		g->setPalette( pal );
		return g;
	};
	a1_graph = makeGraph( QColor( 0x43, 0xb2, 0xff ) );
	a2_graph = makeGraph( QColor( 0x43, 0xb2, 0xff ) );
	b1_graph = makeGraph( QColor( 0xfc, 0x54, 0x31 ) );
	b2_graph = makeGraph( QColor( 0xfc, 0x54, 0x31 ) );

	// waveform modification buttons
	m_loadButton = makeButton( "load_active", "load_inactive", "Load a waveform from a sample file" );
	m_phaseLeftButton = makeButton( "phl_active", "phl_inactive", "Shift phase by -15 degrees" );
	m_phaseRightButton = makeButton( "phr_active", "phr_inactive", "Shift phase by +15 degrees" );
	m_normalizeButton = makeButton( "norm_active", "norm_inactive", "Normalize" );
	m_invertButton = makeButton( "inv_active", "inv_inactive", "Invert" );
	m_smoothButton = makeButton( "smooth_active", "smooth_inactive", "Smooth" );

	m_sinWaveButton = makeButton( "sin_active", "sin_inactive", "Sine wave" );
	m_triWaveButton = makeButton( "tri_active", "tri_inactive", "Triangle wave" );
	m_sawWaveButton = makeButton( "saw_active", "saw_inactive", "Saw wave" );
	m_sqrWaveButton = makeButton( "sqr_active", "sqr_inactive", "Square wave" );

	connect( m_sinWaveButton, SIGNAL( clicked() ), this, SLOT( sinWaveClicked() ) );
	connect( m_triWaveButton, SIGNAL( clicked() ), this, SLOT( triWaveClicked() ) );
	connect( m_sawWaveButton, SIGNAL( clicked() ), this, SLOT( sawWaveClicked() ) );
	connect( m_sqrWaveButton, SIGNAL( clicked() ), this, SLOT( sqrWaveClicked() ) );
	connect( m_normalizeButton, SIGNAL( clicked() ), this, SLOT( normalizeClicked() ) );
	connect( m_invertButton, SIGNAL( clicked() ), this, SLOT( invertClicked() ) );
	connect( m_smoothButton, SIGNAL( clicked() ), this, SLOT( smoothClicked() ) );
	connect( m_phaseLeftButton, SIGNAL( clicked() ), this, SLOT( phaseLeftClicked() ) );
	connect( m_phaseRightButton, SIGNAL( clicked() ), this, SLOT( phaseRightClicked() ) );
	connect( m_loadButton, SIGNAL( clicked() ), this, SLOT( loadClicked() ) );

	connect( a1_selectButton, SIGNAL( clicked() ), this, SLOT( updateLayout() ) );
	connect( a2_selectButton, SIGNAL( clicked() ), this, SLOT( updateLayout() ) );
	connect( b1_selectButton, SIGNAL( clicked() ), this, SLOT( updateLayout() ) );
	connect( b2_selectButton, SIGNAL( clicked() ), this, SLOT( updateLayout() ) );

	auto * graphGrid = new QGridLayout;
	for( auto * g : { a1_graph, a2_graph, b1_graph, b2_graph } )
	{
		graphGrid->addWidget( g, 0, 0 );
	}

	auto * selectRow = new QHBoxLayout;
	selectRow->setSpacing( 6 );
	for( auto * btn : { a1_selectButton, a2_selectButton, b1_selectButton, b2_selectButton } )
	{
		selectRow->addWidget( btn );
	}
	selectRow->addSpacing( 14 );
	for( auto * btn : { m_loadButton, m_phaseLeftButton, m_phaseRightButton, m_normalizeButton, m_invertButton, m_smoothButton } )
	{
		selectRow->addWidget( btn );
	}
	selectRow->addSpacing( 14 );
	for( auto * btn : { m_sinWaveButton, m_triWaveButton, m_sawWaveButton, m_sqrWaveButton } )
	{
		selectRow->addWidget( btn );
	}
	selectRow->addStretch( 1 );

	auto * modRowA = new QHBoxLayout;
	modRowA->addWidget( new QLabel( tr( "A mod:" ), this ) );
	for( auto * btn : { amod_mixButton, amod_amButton, amod_rmButton, amod_pmButton } )
	{
		modRowA->addWidget( btn );
	}
	modRowA->addStretch( 1 );

	auto * modRowB = new QHBoxLayout;
	modRowB->addWidget( new QLabel( tr( "B mod:" ), this ) );
	for( auto * btn : { bmod_mixButton, bmod_amButton, bmod_rmButton, bmod_pmButton } )
	{
		modRowB->addWidget( btn );
	}
	modRowB->addStretch( 1 );

	mainLayout->addLayout( selectRow );
	mainLayout->addLayout( graphGrid );
	mainLayout->addLayout( modRowA );
	mainLayout->addLayout( modRowB );
	mainLayout->addStretch( 1 );

	updateLayout();
}

void WatsynView::updateLayout()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->show();
			a2_graph->hide();
			b1_graph->hide();
			b2_graph->hide();
			break;
		case A2_OSC:
			a1_graph->hide();
			a2_graph->show();
			b1_graph->hide();
			b2_graph->hide();
			break;
		case B1_OSC:
			a1_graph->hide();
			a2_graph->hide();
			b1_graph->show();
			b2_graph->hide();
			break;
		case B2_OSC:
			a1_graph->hide();
			a2_graph->hide();
			b1_graph->hide();
			b2_graph->show();
			break;
	}
}



void WatsynView::sinWaveClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->setWaveToSine();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->setWaveToSine();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->setWaveToSine();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->setWaveToSine();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::triWaveClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->setWaveToTriangle();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->setWaveToTriangle();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->setWaveToTriangle();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->setWaveToTriangle();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::sawWaveClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->setWaveToSaw();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->setWaveToSaw();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->setWaveToSaw();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->setWaveToSaw();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::sqrWaveClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->setWaveToSquare();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->setWaveToSquare();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->setWaveToSquare();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->setWaveToSquare();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::normalizeClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->normalize();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->normalize();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->normalize();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->normalize();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::invertClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->invert();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->invert();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->invert();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->invert();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::smoothClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->smooth();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->smooth();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->smooth();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->smooth();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::phaseLeftClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->shiftPhase( -15 );
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->shiftPhase( -15 );
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->shiftPhase( -15 );
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->shiftPhase( -15 );
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::phaseRightClicked()
{
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->shiftPhase( 15 );
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->shiftPhase( 15 );
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->shiftPhase( 15 );
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->shiftPhase( 15 );
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::loadClicked()
{
	QString fileName;
	switch( m_selectedGraphGroup->model()->value() )
	{
		case A1_OSC:
			a1_graph->model()->setWaveToUser();
			Engine::getSong()->setModified();
			break;
		case A2_OSC:
			a2_graph->model()->setWaveToUser();
			Engine::getSong()->setModified();
			break;
		case B1_OSC:
			b1_graph->model()->setWaveToUser();
			Engine::getSong()->setModified();
			break;
		case B2_OSC:
			b2_graph->model()->setWaveToUser();
			Engine::getSong()->setModified();
			break;
	}
}


void WatsynView::modelChanged()
{
	auto w = castModel<WatsynInstrument>();

	a1_volKnob -> setModel( &w -> a1_vol );
	a2_volKnob -> setModel( &w -> a2_vol );
	b1_volKnob -> setModel( &w -> b1_vol );
	b2_volKnob -> setModel( &w -> b2_vol );

	a1_panKnob -> setModel( &w -> a1_pan );
	a2_panKnob -> setModel( &w -> a2_pan );
	b1_panKnob -> setModel( &w -> b1_pan );
	b2_panKnob -> setModel( &w -> b2_pan );

	a1_multKnob -> setModel( &w -> a1_mult );
	a2_multKnob -> setModel( &w -> a2_mult );
	b1_multKnob -> setModel( &w -> b1_mult );
	b2_multKnob -> setModel( &w -> b2_mult );

	a1_ltuneKnob -> setModel( &w -> a1_ltune );
	a2_ltuneKnob -> setModel( &w -> a2_ltune );
	b1_ltuneKnob -> setModel( &w -> b1_ltune );
	b2_ltuneKnob -> setModel( &w -> b2_ltune );

	a1_rtuneKnob -> setModel( &w -> a1_rtune );
	a2_rtuneKnob -> setModel( &w -> a2_rtune );
	b1_rtuneKnob -> setModel( &w -> b1_rtune );
	b2_rtuneKnob -> setModel( &w -> b2_rtune );

	m_abmixKnob -> setModel( &w -> m_abmix );

	m_selectedGraphGroup -> setModel( &w -> m_selectedGraph );

	m_aModGroup -> setModel( &w -> m_amod );
	m_bModGroup -> setModel( &w -> m_bmod );

	a1_graph -> setModel( &w -> a1_graph );
	a2_graph -> setModel( &w -> a2_graph );
	b1_graph -> setModel( &w -> b1_graph );
	b2_graph -> setModel( &w -> b2_graph );

	m_envAmtKnob -> setModel( &w -> m_envAmt );
	m_envAttKnob -> setModel( &w -> m_envAtt );
	m_envHoldKnob -> setModel( &w -> m_envHold );
	m_envDecKnob -> setModel( &w -> m_envDec );

	m_xtalkKnob -> setModel( &w -> m_xtalk );
}


} // namespace gui



extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model *m, void * )
{
	return( new WatsynInstrument( static_cast<InstrumentTrack *>( m ) ) );
}


}


} // namespace lmms
