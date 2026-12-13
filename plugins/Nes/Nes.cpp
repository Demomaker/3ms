/* Nes.cpp - A NES instrument plugin for LMMS
 *                        
 * Copyright (c) 2014 Vesa Kivimäki
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "Nes.h"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "Oscillator.h"

#include "embed.h"
#include "lmms_math.h"
#include "plugin_export.h"

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT nes_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"Nescaline",
	QT_TRANSLATE_NOOP( "PluginBrowser",
				"A NES-like synthesizer" ),
	"Vesa Kivimäki <contact/dot/diizy/at/nbl/dot/fi>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	nullptr,
	nullptr,
} ;

}


NesObject::NesObject( NesInstrument * nes, const sample_rate_t samplerate, NotePlayHandle * nph ) :
	m_parent( nes ),
	m_samplerate( samplerate ),
	m_nph( nph )
{
	m_pitchUpdateCounter = 0;
	m_pitchUpdateFreq = wavelength( 60.0f );	
	
	m_LFSR = LFSR_INIT;
	
	m_ch1Counter = 0;
	m_ch2Counter = 0;
	m_ch3Counter = 0;
	m_ch4Counter = 0;
	
	m_ch1EnvCounter = 0;
	m_ch2EnvCounter = 0;
	m_ch4EnvCounter = 0;
	
	m_ch1EnvValue = 15;
	m_ch2EnvValue = 15;
	m_ch4EnvValue = 15;
	
	m_ch1SweepCounter = 0;
	m_ch2SweepCounter = 0;
	m_ch4SweepCounter = 0;
	
	m_12Last = 0.0f;
	m_34Last = 0.0f;
	
	m_maxWlen = wavelength( MIN_FREQ );
	
	m_nsf = NES_SIMPLE_FILTER * ( m_samplerate / 44100.0 );
	
	m_lastNoteFreq = 0;
	m_lastNoiseFreq = -1.0f; // value that is always different than noisefreq so it gets updated at start
	
	m_vibratoPhase = 0;
	
	updatePitch();
}


void NesObject::renderOutput( SampleFrame* buf, f_cnt_t frames )
{
	////////////////////////////////
	//	                          //
	//  variables for processing  //
	//                            //
	////////////////////////////////
	
	bool ch1Enabled = m_parent->m_ch1Enabled.value();
	bool ch2Enabled = m_parent->m_ch2Enabled.value();
	bool ch3Enabled = m_parent->m_ch3Enabled.value();
	bool ch4Enabled = m_parent->m_ch4Enabled.value();
	
	float ch1DutyCycle = DUTY_CYCLE[ m_parent->m_ch1DutyCycle.value() ];
	int ch1EnvLen = wavelength( floorf( 240.0 / ( m_parent->m_ch1EnvLen.value() + 1 ) ) );
	bool ch1EnvLoop = m_parent->m_ch1EnvLooped.value();
	
	float ch2DutyCycle = DUTY_CYCLE[ m_parent->m_ch2DutyCycle.value() ];
	int ch2EnvLen = wavelength( floorf( 240.0 / ( m_parent->m_ch2EnvLen.value() + 1 ) ) );
	bool ch2EnvLoop = m_parent->m_ch2EnvLooped.value();
	
	int ch4EnvLen = wavelength( floorf( 240.0 / ( m_parent->m_ch4EnvLen.value() + 1 ) ) );
	bool ch4EnvLoop = m_parent->m_ch4EnvLooped.value();
	
	// processing variables for operators
	int ch1;
	int ch2;
	int ch3;
	int ch4;
	
	// levels for generators (used for dc offset compensation)
	int ch1Level;
	int ch2Level;
	int ch3Level;
	int ch4Level;
	
	int ch1SweepRate = wavelength( floorf( 120.0 / ( m_parent->m_ch1SweepRate.value() + 1 ) ) );
	int ch2SweepRate = wavelength( floorf( 120.0 / ( m_parent->m_ch2SweepRate.value() + 1 ) ) );
	int ch4SweepRate = wavelength( floorf( 60.0f / ( 8.0f - qAbs( m_parent->m_ch4Sweep.value() ) ) ) );

	int ch1Sweep = static_cast<int>( m_parent->m_ch1SweepAmt.value() * -1.0 );
	int ch2Sweep = static_cast<int>( m_parent->m_ch2SweepAmt.value() * -1.0 );

	int ch4Sweep = 0;
	if( m_parent->m_ch4Sweep.value() != 0.0f )
	{
		ch4Sweep = m_parent->m_ch4Sweep.value() > 0.0f
			? -1
			: 1;
	}

	// the amounts are inverted so we correct them here
	if( ch1Sweep > 0 )
	{
		ch1Sweep = 8 - ch1Sweep;
	}
	if( ch1Sweep < 0 )
	{
		ch1Sweep = -8 - ch1Sweep;
	}

	if( ch2Sweep > 0 )
	{
		ch2Sweep = 8 - ch2Sweep;
	}
	if( ch2Sweep < 0 )
	{
		ch2Sweep = -8 - ch2Sweep;
	}
	
		
	// start framebuffer loop
		
	for( f_cnt_t f = 0; f < frames; f++ )
	{
		////////////////////////////////
		//	                          //
		//        pitch update        //
		//                            //
		////////////////////////////////
		
		m_pitchUpdateCounter++;
		if( m_pitchUpdateCounter >= m_pitchUpdateFreq )
		{
			updatePitch();
			m_pitchUpdateCounter = 0;
		}


		////////////////////////////////
		//	                          //
		//        channel 1           //
		//                            //
		////////////////////////////////

		// render pulse wave
		if( m_wlen1 <= m_maxWlen && m_wlen1 >= MIN_WLEN && ch1Enabled )
		{
			ch1Level = m_parent->m_ch1EnvEnabled.value()
				? static_cast<int>( ( m_parent->m_ch1Volume.value() * m_ch1EnvValue ) / 15.0 )
				: static_cast<int>( m_parent->m_ch1Volume.value() );
			ch1 = m_ch1Counter > m_wlen1 * ch1DutyCycle 
				? 0
				: ch1Level;
		}
		else ch1 = ch1Level = 0;
		
		// update sweep
		m_ch1SweepCounter++;
		if( m_ch1SweepCounter >= ch1SweepRate )
		{
			m_ch1SweepCounter = 0;
			if( m_parent->m_ch1SweepEnabled.value() && m_wlen1 <= m_maxWlen && m_wlen1 >= MIN_WLEN )
			{
				// check if the sweep goes up or down
				if( ch1Sweep > 0 )
				{
					m_wlen1 += m_wlen1 >> qAbs( ch1Sweep );
				}
				if( ch1Sweep < 0 )
				{
					m_wlen1 -= m_wlen1 >> qAbs( ch1Sweep );
					m_wlen1--;  // additional minus 1 for ch1 only
				}
			}
		}
					
		// update framecounters
		m_ch1Counter++;
		m_ch1Counter = m_wlen1 ? m_ch1Counter % m_wlen1 : 0;

		m_ch1EnvCounter++;
		if( m_ch1EnvCounter >= ch1EnvLen )
		{
			m_ch1EnvCounter = 0;
			m_ch1EnvValue--;
			if( m_ch1EnvValue < 0 )
			{
				m_ch1EnvValue = ch1EnvLoop ? 15	: 0;
			}
		}
	

		////////////////////////////////
		//	                          //
		//        channel 2           //
		//                            //
		////////////////////////////////

		// render pulse wave
		if( m_wlen2 <= m_maxWlen && m_wlen2 >= MIN_WLEN && ch2Enabled )
		{
			ch2Level = m_parent->m_ch2EnvEnabled.value()
				? static_cast<int>( ( m_parent->m_ch2Volume.value() * m_ch2EnvValue ) / 15.0 )
				: static_cast<int>( m_parent->m_ch2Volume.value() );
			ch2 = m_ch2Counter > m_wlen2 * ch2DutyCycle 
				? 0
				: ch2Level;
		}
		else ch2 = ch2Level = 0;
		
		// update sweep
		m_ch2SweepCounter++;
		if( m_ch2SweepCounter >= ch2SweepRate )
		{
			m_ch2SweepCounter = 0;
			if( m_parent->m_ch2SweepEnabled.value() && m_wlen2 <= m_maxWlen && m_wlen2 >= MIN_WLEN )
			{				
				// check if the sweep goes up or down
				if( ch2Sweep > 0 )
				{
					m_wlen2 += m_wlen2 >> qAbs( ch2Sweep );
				}
				if( ch2Sweep < 0 )
				{
					m_wlen2 -= m_wlen2 >> qAbs( ch2Sweep );
				}
			}
		}
					
		// update framecounters
		m_ch2Counter++;
		m_ch2Counter = m_wlen2 ? m_ch2Counter % m_wlen2 : 0;
		
		m_ch2EnvCounter++;
		if( m_ch2EnvCounter >= ch2EnvLen )
		{
			m_ch2EnvCounter = 0;
			m_ch2EnvValue--;
			if( m_ch2EnvValue < 0 )
			{
				m_ch2EnvValue = ch2EnvLoop
					? 15
					: 0;
			}
		}
		
		
		////////////////////////////////
		//	                          //
		//        channel 3           //
		//                            //
		////////////////////////////////		
		
		// make sure we don't overflow
		m_ch3Counter = m_wlen3 ? m_ch3Counter % m_wlen3 : 0;
		
		// render triangle wave
		if( m_wlen3 <= m_maxWlen && ch3Enabled )
		{
			ch3Level = static_cast<int>( m_parent->m_ch3Volume.value() );
			ch3 = m_wlen3 ? TRIANGLE_WAVETABLE[ ( m_ch3Counter * 32 ) / m_wlen3 ] : 0;
			ch3 = ( ch3 * ch3Level ) / 15;
		}
		else ch3 = ch3Level = 0;
		
		m_ch3Counter++;
		
		
		////////////////////////////////
		//	                          //
		//        channel 4           //
		//                            //
		////////////////////////////////			
		
		// render pseudo noise 
		if( ch4Enabled )
		{
			ch4Level = m_parent->m_ch4EnvEnabled.value()
				? ( static_cast<int>( m_parent->m_ch4Volume.value() ) * m_ch4EnvValue ) / 15
				: static_cast<int>( m_parent->m_ch4Volume.value() );
			ch4 = LFSR()
				? ch4Level
				: 0;
		}
		else ch4 = ch4Level = 0;
		
		// update framecounters
		m_ch4Counter++;
		if( m_ch4Counter >= m_wlen4 )
		{
			m_ch4Counter = 0;
			updateLFSR( m_parent->m_ch4NoiseMode.value() );
		}
		m_ch4EnvCounter++;
		if( m_ch4EnvCounter >= ch4EnvLen )
		{
			m_ch4EnvCounter = 0;
			m_ch4EnvValue--;
			if( m_ch4EnvValue < 0 )
			{
				m_ch4EnvValue = ch4EnvLoop
					? 15
					: 0;
			}
		}
		
		m_ch4SweepCounter++;
		if( m_ch4SweepCounter >= ch4SweepRate )
		{
			m_ch4SweepCounter = 0;
			if( ch4Sweep != 0 )
			{
				int freqN = nearestNoiseFreq( static_cast<float>( m_samplerate ) / m_wlen4 );
				freqN = qBound( 0, freqN + ch4Sweep, 15 );
				m_wlen4 = wavelength( NOISE_FREQS[ freqN ] );

				if( m_wlen4 == 0 && ch4Sweep == 1 ) // a workaround for sweep getting stuck on 0 wavelength
				{
					while( m_wlen4 == 0 )
					{
						m_wlen4 = wavelength( NOISE_FREQS[ ++freqN ] );
					}
				}
			}
		}
		

		////////////////////////////////
		//	                          //
		//  final stage - mixing      //
		//                            //
		////////////////////////////////

		auto pin1 = static_cast<float>(ch1 + ch2);
		// add dithering noise
		pin1 *= 1.0 + ( Oscillator::noiseSample( 0.0f ) * DITHER_AMP );		
		pin1 = pin1 / 30.0f;
		
		pin1 = signedPowf(pin1, NES_DIST);
		
		pin1 = pin1 * 2.0f - 1.0f;
		
		// simple first order iir filter, to simulate the frequency response falloff in nes analog audio output
		pin1 = std::lerp(pin1, m_12Last, m_nsf);
		m_12Last = pin1;

		// compensate DC offset
		pin1 += 1.0f - signedPowf(static_cast<float>(ch1Level + ch2Level) / 30.0f, NES_DIST);
		
		pin1 *= NES_MIXING_12;

		auto pin2 = static_cast<float>(ch3 + ch4);
		// add dithering noise
		pin2 *= 1.0 + ( Oscillator::noiseSample( 0.0f ) * DITHER_AMP );		
		pin2 = pin2 / 30.0f;
		
		pin2 = signedPowf(pin2, NES_DIST);
		
		pin2 = pin2 * 2.0f - 1.0f;

		// simple first order iir filter, to simulate the frequency response falloff in nes analog audio output
		pin2 = std::lerp(pin2, m_34Last, m_nsf);
		m_34Last = pin2;
		
		// compensate DC offset
		pin2 += 1.0f - signedPowf(static_cast<float>(ch3Level + ch4Level) / 30.0f, NES_DIST);
		
		pin2 *= NES_MIXING_34;
		
		const float mixdown = ( pin1 + pin2 ) * NES_MIXING_ALL * m_parent->m_masterVol.value();

		buf[f][0] = mixdown;
		buf[f][1] = mixdown;
		
	} // end framebuffer loop

}


void NesObject::updateVibrato( float * freq )
{
	float vibratoAmt = floorf( m_parent->m_vibrato.value() ) / 15.0f;
	m_vibratoPhase++;
	m_vibratoPhase %= 32;
	float vibratoRatio = 1.0f + ( static_cast<float>( TRIANGLE_WAVETABLE[ m_vibratoPhase ] ) * 0.02f * vibratoAmt );
	*freq *= vibratoRatio;
}


void NesObject::updatePitch()
{
	float freq = m_nph->frequency();
	// if vibrato is active, update vibrato
	if( m_parent->m_vibrato.value() > 0 )
	{
		updateVibrato( &freq );
	}
	// check if frequency has changed, if so, update wavelengths of ch1-3
	if( freq != m_lastNoteFreq )
	{
		m_wlen1 = wavelength( freq * m_parent->m_freq1 );
		m_wlen2 = wavelength( freq * m_parent->m_freq2 );
		m_wlen3 = wavelength( freq * m_parent->m_freq3 );
	}
	// noise channel can use either note freq or preset freqs
	if( m_parent->m_ch4NoiseFreqMode.value() && freq != m_lastNoteFreq ) 
	{
		float f = freq * 2.0f;
		if( m_parent->m_ch4NoiseQuantize.value() ) // note freq can be quantized to the preset freqs
		{
			f = NOISE_FREQS[ nearestNoiseFreq( f ) ];
		}
		m_wlen4 = wavelength( f );
	}
	if( ! m_parent->m_ch4NoiseFreqMode.value() && m_lastNoiseFreq != m_parent->m_ch4NoiseFreq.value() )
	{
		m_wlen4 = wavelength( NOISE_FREQS[ 15 - static_cast<int>( m_parent->m_ch4NoiseFreq.value() ) ] );
		m_lastNoiseFreq = m_parent->m_ch4NoiseFreq.value();
	}
	
	m_lastNoteFreq = freq;
}




NesInstrument::NesInstrument( InstrumentTrack * instrumentTrack ) :
	Instrument( instrumentTrack, &nes_plugin_descriptor ),
	m_ch1Enabled(true, this, tr("Channel 1 enable")),
	m_ch1Crs( 0.f, -24.f, 24.f, 1.f, this, tr( "Channel 1 coarse detune" ) ),
	m_ch1Volume( 15.f, 0.f, 15.f, 1.f, this, tr( "Channel 1 volume" ) ),
	
	m_ch1EnvEnabled(false, this, tr("Channel 1 envelope enable")),
	m_ch1EnvLooped(false, this, tr("Channel 1 envelope loop")),
	m_ch1EnvLen( 0.f, 0.f, 15.f, 1.f, this, tr( "Channel 1 envelope length" ) ),
	
	m_ch1DutyCycle( 0, 0, 3, this, tr( "Channel 1 duty cycle" ) ),
	
	m_ch1SweepEnabled(false, this, tr("Channel 1 sweep enable")),
	m_ch1SweepAmt( 0.f, -7.f, 7.f, 1.f, this, tr( "Channel 1 sweep amount" ) ),
	m_ch1SweepRate( 0.f, 0.f, 7.f, 1.f, this, tr( "Channel 1 sweep rate" ) ),
	
	m_ch2Enabled(true, this, tr("Channel 2 enable")),
	m_ch2Crs( 0.f, -24.f, 24.f, 1.f, this, tr( "Channel 2 coarse detune" ) ),
	m_ch2Volume( 15.f, 0.f, 15.f, 1.f, this, tr( "Channel 2 volume" ) ),
	
	m_ch2EnvEnabled(false, this, tr("Channel 2 envelope enable")),
	m_ch2EnvLooped(false, this, tr("Channel 2 envelope loop")),
	m_ch2EnvLen( 0.f, 0.f, 15.f, 1.f, this, tr( "Channel 2 envelope length" ) ),
	
	m_ch2DutyCycle( 2, 0, 3, this, tr( "Channel 2 duty cycle" ) ),
	
	m_ch2SweepEnabled(false, this, tr("Channel 2 sweep enable")),
	m_ch2SweepAmt( 0.f, -7.f, 7.f, 1.f, this, tr( "Channel 2 sweep amount" ) ),
	m_ch2SweepRate( 0.f, 0.f, 7.f, 1.f, this, tr( "Channel 2 sweep rate" ) ),
	
	//channel 3
	m_ch3Enabled(true, this, tr("Channel 3 enable")),
	m_ch3Crs( 0.f, -24.f, 24.f, 1.f, this, tr( "Channel 3 coarse detune" ) ),
	m_ch3Volume( 15.f, 0.f, 15.f, 1.f, this, tr( "Channel 3 volume" ) ),

	//channel 4
	m_ch4Enabled(false, this, tr("Channel 4 enable")),
	m_ch4Volume( 15.f, 0.f, 15.f, 1.f, this, tr( "Channel 4 volume" ) ),
	
	m_ch4EnvEnabled(false, this, tr("Channel 4 envelope enable")),
	m_ch4EnvLooped(false, this, tr("Channel 4 envelope loop")),
	m_ch4EnvLen( 0.f, 0.f, 15.f, 1.f, this, tr( "Channel 4 envelope length" ) ),
	
	m_ch4NoiseMode(false, this, tr("Channel 4 noise mode")),
	m_ch4NoiseFreqMode(false, this, tr("Channel 4 frequency mode")),
	m_ch4NoiseFreq( 0.f, 0.f, 15.f, 1.f, this, tr( "Channel 4 noise frequency" ) ),
	
	m_ch4Sweep( 0.f, -7.f, 7.f, 1.f, this, tr( "Channel 4 noise frequency sweep" ) ),
	m_ch4NoiseQuantize(true, this, tr("Channel 4 quantize")),
	
	//master
	m_masterVol( 1.0f, 0.0f, 2.0f, 0.01f, this, tr( "Master volume" ) ),
	m_vibrato( 0.0f, 0.0f, 15.0f, 1.0f, this, tr( "Vibrato" ) )
{
	connect( &m_ch1Crs, SIGNAL( dataChanged() ), this, SLOT( updateFreq1() ), Qt::DirectConnection );
	connect( &m_ch2Crs, SIGNAL( dataChanged() ), this, SLOT( updateFreq2() ), Qt::DirectConnection );
	connect( &m_ch3Crs, SIGNAL( dataChanged() ), this, SLOT( updateFreq3() ), Qt::DirectConnection );
	
	updateFreq1();
	updateFreq2();
	updateFreq3();
}



void NesInstrument::playNote( NotePlayHandle * n, SampleFrame* workingBuffer )
{
	const f_cnt_t frames = n->framesLeftForCurrentPeriod();
	const f_cnt_t offset = n->noteOffset();
	
	if (!n->m_pluginData)
	{
		auto nes = new NesObject(this, Engine::audioEngine()->outputSampleRate(), n);
		n->m_pluginData = nes;
	}

	auto nes = static_cast<NesObject*>(n->m_pluginData);

	nes->renderOutput( workingBuffer + offset, frames );
	
	applyRelease( workingBuffer, n );
}


void NesInstrument::deleteNotePluginData( NotePlayHandle * n )
{
	delete static_cast<NesObject *>( n->m_pluginData );
}


void NesInstrument::saveSettings(  QDomDocument & doc, QDomElement & element )
{
		m_ch1Enabled.saveSettings( doc, element, "on1" );
		m_ch1Crs.saveSettings( doc, element, "crs1" );
		m_ch1Volume.saveSettings( doc, element, "vol1" );
	
		m_ch1EnvEnabled.saveSettings( doc, element, "envon1" );
		m_ch1EnvLooped.saveSettings( doc, element, "envloop1" );
		m_ch1EnvLen.saveSettings( doc, element, "envlen1" );
	
		m_ch1DutyCycle.saveSettings( doc, element, "dc1" );
	
		m_ch1SweepEnabled.saveSettings( doc, element, "sweep1" );
		m_ch1SweepAmt.saveSettings( doc, element, "swamt1" );
		m_ch1SweepRate.saveSettings( doc, element, "swrate1" );
	
	// channel 2
		m_ch2Enabled.saveSettings( doc, element, "on2" );
		m_ch2Crs.saveSettings( doc, element, "crs2" );
		m_ch2Volume.saveSettings( doc, element, "vol2" );
	
		m_ch2EnvEnabled.saveSettings( doc, element, "envon2" );
		m_ch2EnvLooped.saveSettings( doc, element, "envloop2" );
		m_ch2EnvLen.saveSettings( doc, element, "envlen2" );
	
		m_ch2DutyCycle.saveSettings( doc, element, "dc2" );
	
		m_ch2SweepEnabled.saveSettings( doc, element, "sweep2" );
		m_ch2SweepAmt.saveSettings( doc, element, "swamt2" );
		m_ch2SweepRate.saveSettings( doc, element, "swrate2" );	
	
	//channel 3
		m_ch3Enabled.saveSettings( doc, element, "on3" );
		m_ch3Crs.saveSettings( doc, element, "crs3" );
		m_ch3Volume.saveSettings( doc, element, "vol3" );

	//channel 4
		m_ch4Enabled.saveSettings( doc, element, "on4" );
		m_ch4Volume.saveSettings( doc, element, "vol4" );
	
		m_ch4EnvEnabled.saveSettings( doc, element, "envon4" );
		m_ch4EnvLooped.saveSettings( doc, element, "envloop4" );
		m_ch4EnvLen.saveSettings( doc, element, "envlen4" );
	
		m_ch4NoiseMode.saveSettings( doc, element, "nmode4" );
		m_ch4NoiseFreqMode.saveSettings( doc, element, "nfrqmode4" );
		m_ch4NoiseFreq.saveSettings( doc, element, "nfreq4" );
		
		m_ch4NoiseQuantize.saveSettings( doc, element, "nq4" );
		m_ch4Sweep.saveSettings( doc, element, "nswp4" );
	
	//master
		m_masterVol.saveSettings( doc, element, "vol" );
		m_vibrato.saveSettings( doc, element, "vibr" );	
}


void NesInstrument::loadSettings( const QDomElement & element )
{
		m_ch1Enabled.loadSettings(  element, "on1" );
		m_ch1Crs.loadSettings(  element, "crs1" );
		m_ch1Volume.loadSettings(  element, "vol1" );
	
		m_ch1EnvEnabled.loadSettings(  element, "envon1" );
		m_ch1EnvLooped.loadSettings(  element, "envloop1" );
		m_ch1EnvLen.loadSettings(  element, "envlen1" );
	
		m_ch1DutyCycle.loadSettings(  element, "dc1" );
	
		m_ch1SweepEnabled.loadSettings(  element, "sweep1" );
		m_ch1SweepAmt.loadSettings(  element, "swamt1" );
		m_ch1SweepRate.loadSettings(  element, "swrate1" );
	
	// channel 2
		m_ch2Enabled.loadSettings(  element, "on2" );
		m_ch2Crs.loadSettings(  element, "crs2" );
		m_ch2Volume.loadSettings(  element, "vol2" );
	
		m_ch2EnvEnabled.loadSettings(  element, "envon2" );
		m_ch2EnvLooped.loadSettings(  element, "envloop2" );
		m_ch2EnvLen.loadSettings(  element, "envlen2" );
	
		m_ch2DutyCycle.loadSettings(  element, "dc2" );
	
		m_ch2SweepEnabled.loadSettings(  element, "sweep2" );
		m_ch2SweepAmt.loadSettings(  element, "swamt2" );
		m_ch2SweepRate.loadSettings(  element, "swrate2" );	
	
	//channel 3
		m_ch3Enabled.loadSettings(  element, "on3" );
		m_ch3Crs.loadSettings(  element, "crs3" );
		m_ch3Volume.loadSettings(  element, "vol3" );

	//channel 4
		m_ch4Enabled.loadSettings(  element, "on4" );
		m_ch4Volume.loadSettings(  element, "vol4" );
	
		m_ch4EnvEnabled.loadSettings(  element, "envon4" );
		m_ch4EnvLooped.loadSettings(  element, "envloop4" );
		m_ch4EnvLen.loadSettings(  element, "envlen4" );
	
		m_ch4NoiseMode.loadSettings(  element, "nmode4" );
		m_ch4NoiseFreqMode.loadSettings(  element, "nfrqmode4" );
		m_ch4NoiseFreq.loadSettings(  element, "nfreq4" );
		
		m_ch4NoiseQuantize.loadSettings(  element, "nq4" );
		m_ch4Sweep.loadSettings(  element, "nswp4" );
	
	//master
		m_masterVol.loadSettings(  element, "vol" );
		m_vibrato.loadSettings(  element, "vibr" );	
}	


QString NesInstrument::nodeName() const
{
	return( nes_plugin_descriptor.name );
}


gui::PluginView* NesInstrument::instantiateView( QWidget * parent )
{
	return( new gui::NesInstrumentView( this, parent ) );
}



void NesInstrument::updateFreq1()
{
	m_freq1 = std::exp2(m_ch1Crs.value() / 12.0f);
}


void NesInstrument::updateFreq2()
{
	m_freq2 = std::exp2(m_ch2Crs.value() / 12.0f);
}


void NesInstrument::updateFreq3()
{
	m_freq3 = std::exp2(m_ch3Crs.value() / 12.0f);
}


namespace gui
{




NesInstrumentView::NesInstrumentView( Instrument * instrument,	QWidget * parent ) :
	InstrumentView( instrument, parent )
{
	setAutoFillBackground( true );

	auto makeKnob = [this]( const char * label, const char * hint ) {
		auto * knob = new Knob( KnobType::Bright26, tr( label ), this, Knob::LabelRendering::LegacyFixedFontSize );
		knob->setHintText( tr( hint ), "" );
		return knob;
	};
	auto makeLed = [this]( const char * caption, const char * tip ) {
		auto * wrap = new QWidget( this );
		auto * lay = new QVBoxLayout( wrap );
		lay->setContentsMargins( 0, 0, 0, 0 );
		lay->setSpacing( 1 );
		auto * led = new PixmapButton( wrap, nullptr );
		led->setCheckable( true );
		led->setActiveGraphic( PLUGIN_NAME::getIconPixmap( "nesled_on" ) );
		led->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( "nesled_off" ) );
		led->setToolTip( tr( tip ) );
		lay->addWidget( led, 0, Qt::AlignHCenter );
		auto * cap = new QLabel( tr( caption ), wrap );
		cap->setAlignment( Qt::AlignHCenter );
		lay->addWidget( cap );
		return std::pair<PixmapButton*, QWidget*>{ led, wrap };
	};
	auto makeDcLed = [this]( const char * activeName, const char * tip ) {
		auto * btn = new PixmapButton( this, nullptr );
		btn->setActiveGraphic( PLUGIN_NAME::getIconPixmap( activeName ) );
		btn->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( "nesdc_off" ) );
		btn->setToolTip( tr( tip ) );
		return btn;
	};

	auto * mainLayout = new QVBoxLayout( this );
	mainLayout->setContentsMargins( 10, 10, 10, 10 );
	mainLayout->setSpacing( 10 );

	auto channelGroup = [this, &mainLayout]( const QString & title ) {
		auto * grp = new QGroupBox( title, this );
		auto * lay = new QVBoxLayout( grp );
		lay->setSpacing( 6 );
		mainLayout->addWidget( grp );
		return std::pair<QGroupBox*, QVBoxLayout*>{ grp, lay };
	};

	// channel 1
	{
		auto [grp, lay] = channelGroup( tr( "Channel 1 (Pulse 1)" ) );
		auto * togRow = new QHBoxLayout;
		auto [e1, w1] = makeLed( "On", "Enable channel 1" ); m_ch1EnabledBtn = e1; togRow->addWidget( w1 );
		auto [e2, w2] = makeLed( "Env", "Enable envelope 1" ); m_ch1EnvEnabledBtn = e2; togRow->addWidget( w2 );
		auto [e3, w3] = makeLed( "Loop", "Enable envelope 1 loop" ); m_ch1EnvLoopedBtn = e3; togRow->addWidget( w3 );
		auto [e4, w4] = makeLed( "Sweep", "Enable sweep 1" ); m_ch1SweepEnabledBtn = e4; togRow->addWidget( w4 );
		togRow->addStretch( 1 );
		lay->addLayout( togRow );

		m_ch1VolumeKnob = makeKnob( "VOL", "Volume" );
		m_ch1CrsKnob = makeKnob( "COARSE", "Coarse detune" );
		m_ch1EnvLenKnob = makeKnob( "ENV LEN", "Envelope length" );
		m_ch1SweepAmtKnob = makeKnob( "SWP AMT", "Sweep amount" );
		m_ch1SweepRateKnob = makeKnob( "SWP RATE", "Sweep rate" );
		auto * knobRow = new QHBoxLayout;
		knobRow->setSpacing( 10 );
		for( auto * k : { m_ch1VolumeKnob, m_ch1CrsKnob, m_ch1EnvLenKnob, m_ch1SweepAmtKnob, m_ch1SweepRateKnob } )
		{
			knobRow->addWidget( k );
		}
		knobRow->addStretch( 1 );
		lay->addLayout( knobRow );

		auto * dc1 = makeDcLed( "nesdc1_on", "12.5% Duty cycle" );
		auto * dc2 = makeDcLed( "nesdc2_on", "25% Duty cycle" );
		auto * dc3 = makeDcLed( "nesdc3_on", "50% Duty cycle" );
		auto * dc4 = makeDcLed( "nesdc4_on", "75% Duty cycle" );
		m_ch1DutyCycleGrp = new AutomatableButtonGroup( this );
		m_ch1DutyCycleGrp->addButton( dc1 );
		m_ch1DutyCycleGrp->addButton( dc2 );
		m_ch1DutyCycleGrp->addButton( dc3 );
		m_ch1DutyCycleGrp->addButton( dc4 );
		auto * dcRow = new QHBoxLayout;
		dcRow->addWidget( new QLabel( tr( "Duty:" ), grp ) );
		for( auto * b : { dc1, dc2, dc3, dc4 } )
		{
			dcRow->addWidget( b );
		}
		dcRow->addStretch( 1 );
		lay->addLayout( dcRow );
	}

	// channel 2
	{
		auto [grp, lay] = channelGroup( tr( "Channel 2 (Pulse 2)" ) );
		auto * togRow = new QHBoxLayout;
		auto [e1, w1] = makeLed( "On", "Enable channel 2" ); m_ch2EnabledBtn = e1; togRow->addWidget( w1 );
		auto [e2, w2] = makeLed( "Env", "Enable envelope 2" ); m_ch2EnvEnabledBtn = e2; togRow->addWidget( w2 );
		auto [e3, w3] = makeLed( "Loop", "Enable envelope 2 loop" ); m_ch2EnvLoopedBtn = e3; togRow->addWidget( w3 );
		auto [e4, w4] = makeLed( "Sweep", "Enable sweep 2" ); m_ch2SweepEnabledBtn = e4; togRow->addWidget( w4 );
		togRow->addStretch( 1 );
		lay->addLayout( togRow );

		m_ch2VolumeKnob = makeKnob( "VOL", "Volume" );
		m_ch2CrsKnob = makeKnob( "COARSE", "Coarse detune" );
		m_ch2EnvLenKnob = makeKnob( "ENV LEN", "Envelope length" );
		m_ch2SweepAmtKnob = makeKnob( "SWP AMT", "Sweep amount" );
		m_ch2SweepRateKnob = makeKnob( "SWP RATE", "Sweep rate" );
		auto * knobRow = new QHBoxLayout;
		knobRow->setSpacing( 10 );
		for( auto * k : { m_ch2VolumeKnob, m_ch2CrsKnob, m_ch2EnvLenKnob, m_ch2SweepAmtKnob, m_ch2SweepRateKnob } )
		{
			knobRow->addWidget( k );
		}
		knobRow->addStretch( 1 );
		lay->addLayout( knobRow );

		auto * dc1 = makeDcLed( "nesdc1_on", "12.5% Duty cycle" );
		auto * dc2 = makeDcLed( "nesdc2_on", "25% Duty cycle" );
		auto * dc3 = makeDcLed( "nesdc3_on", "50% Duty cycle" );
		auto * dc4 = makeDcLed( "nesdc4_on", "75% Duty cycle" );
		m_ch2DutyCycleGrp = new AutomatableButtonGroup( this );
		m_ch2DutyCycleGrp->addButton( dc1 );
		m_ch2DutyCycleGrp->addButton( dc2 );
		m_ch2DutyCycleGrp->addButton( dc3 );
		m_ch2DutyCycleGrp->addButton( dc4 );
		auto * dcRow = new QHBoxLayout;
		dcRow->addWidget( new QLabel( tr( "Duty:" ), grp ) );
		for( auto * b : { dc1, dc2, dc3, dc4 } )
		{
			dcRow->addWidget( b );
		}
		dcRow->addStretch( 1 );
		lay->addLayout( dcRow );
	}

	// channel 3
	{
		auto [grp, lay] = channelGroup( tr( "Channel 3 (Triangle)" ) );
		auto * togRow = new QHBoxLayout;
		auto [e1, w1] = makeLed( "On", "Enable channel 3" ); m_ch3EnabledBtn = e1; togRow->addWidget( w1 );
		togRow->addStretch( 1 );
		lay->addLayout( togRow );

		m_ch3VolumeKnob = makeKnob( "VOL", "Volume" );
		m_ch3CrsKnob = makeKnob( "COARSE", "Coarse detune" );
		auto * knobRow = new QHBoxLayout;
		knobRow->setSpacing( 10 );
		knobRow->addWidget( m_ch3VolumeKnob );
		knobRow->addWidget( m_ch3CrsKnob );
		knobRow->addStretch( 1 );
		lay->addLayout( knobRow );
	}

	// channel 4
	{
		auto [grp, lay] = channelGroup( tr( "Channel 4 (Noise)" ) );
		auto * togRow = new QHBoxLayout;
		auto [e1, w1] = makeLed( "On", "Enable channel 4" ); m_ch4EnabledBtn = e1; togRow->addWidget( w1 );
		auto [e2, w2] = makeLed( "Env", "Enable envelope 4" ); m_ch4EnvEnabledBtn = e2; togRow->addWidget( w2 );
		auto [e3, w3] = makeLed( "Loop", "Enable envelope 4 loop" ); m_ch4EnvLoopedBtn = e3; togRow->addWidget( w3 );
		auto [e4, w4] = makeLed( "Quant", "Quantize noise frequency when using note frequency" ); m_ch4NoiseQuantizeBtn = e4; togRow->addWidget( w4 );
		auto [e5, w5] = makeLed( "Note freq", "Use note frequency for noise" ); m_ch4NoiseFreqModeBtn = e5; togRow->addWidget( w5 );
		auto [e6, w6] = makeLed( "Mode", "Noise mode" ); m_ch4NoiseModeBtn = e6; togRow->addWidget( w6 );
		togRow->addStretch( 1 );
		lay->addLayout( togRow );

		m_ch4VolumeKnob = makeKnob( "VOL", "Volume" );
		m_ch4NoiseFreqKnob = makeKnob( "FREQ", "Noise Frequency" );
		m_ch4EnvLenKnob = makeKnob( "ENV LEN", "Envelope length" );
		m_ch4SweepKnob = makeKnob( "SWEEP", "Frequency sweep" );
		auto * knobRow = new QHBoxLayout;
		knobRow->setSpacing( 10 );
		for( auto * k : { m_ch4VolumeKnob, m_ch4NoiseFreqKnob, m_ch4EnvLenKnob, m_ch4SweepKnob } )
		{
			knobRow->addWidget( k );
		}
		knobRow->addStretch( 1 );
		lay->addLayout( knobRow );
	}

	// master
	auto * masterRow = new QHBoxLayout;
	masterRow->setSpacing( 10 );
	masterRow->addWidget( new QLabel( tr( "Master:" ), this ) );
	m_masterVolKnob = makeKnob( "VOLUME", "Master volume" );
	m_vibratoKnob = makeKnob( "VIBRATO", "Vibrato" );
	masterRow->addWidget( m_masterVolKnob );
	masterRow->addWidget( m_vibratoKnob );
	masterRow->addStretch( 1 );
	mainLayout->addLayout( masterRow );

	mainLayout->addStretch( 1 );
}



void NesInstrumentView::modelChanged()
{
	auto nes = castModel<NesInstrument>();

	m_ch1EnabledBtn->setModel( &nes->m_ch1Enabled );
	m_ch1CrsKnob->setModel( &nes->m_ch1Crs );
	m_ch1VolumeKnob->setModel( &nes->m_ch1Volume );

	m_ch1EnvEnabledBtn->setModel( &nes->m_ch1EnvEnabled );
	m_ch1EnvLoopedBtn->setModel( &nes->m_ch1EnvLooped );
	m_ch1EnvLenKnob->setModel( &nes->m_ch1EnvLen );

	m_ch1DutyCycleGrp->setModel( &nes->m_ch1DutyCycle );

	m_ch1SweepEnabledBtn->setModel( &nes->m_ch1SweepEnabled );
	m_ch1SweepAmtKnob->setModel( &nes->m_ch1SweepAmt );
	m_ch1SweepRateKnob->setModel( &nes->m_ch1SweepRate );

	// channel 2
	m_ch2EnabledBtn->setModel( &nes->m_ch2Enabled );
	m_ch2CrsKnob->setModel( &nes->m_ch2Crs );
	m_ch2VolumeKnob->setModel( &nes->m_ch2Volume );

	m_ch2EnvEnabledBtn->setModel( &nes->m_ch2EnvEnabled );
	m_ch2EnvLoopedBtn->setModel( &nes->m_ch2EnvLooped );
	m_ch2EnvLenKnob->setModel( &nes->m_ch2EnvLen );

	m_ch2DutyCycleGrp->setModel( &nes->m_ch2DutyCycle );

	m_ch2SweepEnabledBtn->setModel( &nes->m_ch2SweepEnabled );
	m_ch2SweepAmtKnob->setModel( &nes->m_ch2SweepAmt );
	m_ch2SweepRateKnob->setModel( &nes->m_ch2SweepRate );

	//channel 3
	m_ch3EnabledBtn->setModel( &nes->m_ch3Enabled );
	m_ch3CrsKnob->setModel( &nes->m_ch3Crs );
	m_ch3VolumeKnob->setModel( &nes->m_ch3Volume );

	//channel 4
	m_ch4EnabledBtn->setModel( &nes->m_ch4Enabled );
	m_ch4VolumeKnob->setModel( &nes->m_ch4Volume );

	m_ch4EnvEnabledBtn->setModel( &nes->m_ch4EnvEnabled );
	m_ch4EnvLoopedBtn->setModel( &nes->m_ch4EnvLooped );
	m_ch4EnvLenKnob->setModel( &nes->m_ch4EnvLen );

	m_ch4NoiseModeBtn->setModel( &nes->m_ch4NoiseMode );
	m_ch4NoiseFreqModeBtn->setModel( &nes->m_ch4NoiseFreqMode );
	m_ch4NoiseFreqKnob->setModel( &nes->m_ch4NoiseFreq );

	m_ch4SweepKnob->setModel( &nes->m_ch4Sweep );
	m_ch4NoiseQuantizeBtn->setModel( &nes->m_ch4NoiseQuantize );

	//master
	m_masterVolKnob->setModel( &nes->m_masterVol );
	m_vibratoKnob->setModel( &nes->m_vibrato );		
}


} // namespace gui


extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model *m, void * _data )
{
	return( new NesInstrument( static_cast<InstrumentTrack *>( m ) ) );
}


}


} // namespace lmms
