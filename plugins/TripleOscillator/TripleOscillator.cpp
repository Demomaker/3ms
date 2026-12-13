/*
 * TripleOscillator.cpp - powerful instrument with three oscillators
 *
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


#include <QDomElement>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include "TripleOscillator.h"
#include "AudioEngine.h"
#include "AutomatableButton.h"
#include "Engine.h"
#include "FileDialog.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "NotePlayHandle.h"
#include "Oscillator.h"
#include "PathUtil.h"
#include "PixmapButton.h"
#include "SampleBuffer.h"
#include "Song.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT tripleoscillator_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"TripleOscillator",
	QT_TRANSLATE_NOOP( "PluginBrowser",
				"Three powerful oscillators you can modulate "
				"in several ways" ),
	"Tobias Doerffel <tobydox/at/users.sf.net>",
	0x0110,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	nullptr,
	nullptr,
} ;

}



OscillatorObject::OscillatorObject( Model * _parent, int _idx ) :
	Model( _parent ),
	m_volumeModel( DefaultVolume / NUM_OF_OSCILLATORS, MinVolume,
			MaxVolume, 1.0f, this, tr( "Osc %1 volume" ).arg( _idx+1 ) ),
	m_panModel( DefaultPanning, PanningLeft, PanningRight, 1.0f, this,
			tr( "Osc %1 panning" ).arg( _idx+1 ) ),
	m_coarseModel( -_idx*KeysPerOctave,
			-2 * KeysPerOctave, 2 * KeysPerOctave, 1.0f, this,
			tr( "Osc %1 coarse detuning" ).arg( _idx+1 ) ),
	m_fineLeftModel( 0.0f, -100.0f, 100.0f, 1.0f, this,
			tr( "Osc %1 fine detuning left" ).arg( _idx+1 ) ),
	m_fineRightModel( 0.0f, -100.0f, 100.0f, 1.0f, this,
			tr( "Osc %1 fine detuning right" ).arg( _idx + 1 ) ),
	m_phaseOffsetModel( 0.0f, 0.0f, 360.0f, 1.0f, this,
			tr( "Osc %1 phase-offset" ).arg( _idx+1 ) ),
	m_stereoPhaseDetuningModel( 0.0f, 0.0f, 360.0f, 1.0f, this,
			tr( "Osc %1 stereo phase-detuning" ).arg( _idx+1 ) ),
	m_waveShapeModel( static_cast<int>(Oscillator::WaveShape::Sine), 0,
			Oscillator::NumWaveShapes-1, this,
			tr( "Osc %1 wave shape" ).arg( _idx+1 ) ),
	m_modulationAlgoModel( static_cast<int>(Oscillator::ModulationAlgo::SignalMix), 0,
				Oscillator::NumModulationAlgos-1, this,
				tr( "Modulation type %1" ).arg( _idx+1 ) ),
	m_useWaveTableModel(true),

	m_sampleBuffer( new SampleBuffer ),
	m_volumeLeft( 0.0f ),
	m_volumeRight( 0.0f ),
	m_detuningLeft( 0.0f ),
	m_detuningRight( 0.0f ),
	m_phaseOffsetLeft( 0.0f ),
	m_phaseOffsetRight( 0.0f ),
	m_useWaveTable( true )
{
	// Connect knobs with Oscillators' inputs
	connect( &m_volumeModel, SIGNAL( dataChanged() ),
					this, SLOT( updateVolume() ), Qt::DirectConnection );
	connect( &m_panModel, SIGNAL( dataChanged() ),
					this, SLOT( updateVolume() ), Qt::DirectConnection );
	updateVolume();

	connect( &m_coarseModel, SIGNAL( dataChanged() ),
				this, SLOT( updateDetuningLeft() ), Qt::DirectConnection );
	connect( &m_coarseModel, SIGNAL( dataChanged() ),
				this, SLOT( updateDetuningRight() ), Qt::DirectConnection );
	connect( &m_fineLeftModel, SIGNAL( dataChanged() ),
				this, SLOT( updateDetuningLeft() ), Qt::DirectConnection );
	connect( &m_fineRightModel, SIGNAL( dataChanged() ),
				this, SLOT( updateDetuningRight() ), Qt::DirectConnection );
	updateDetuningLeft();
	updateDetuningRight();

	connect( &m_phaseOffsetModel, SIGNAL( dataChanged() ),
			this, SLOT( updatePhaseOffsetLeft() ), Qt::DirectConnection );
	connect( &m_phaseOffsetModel, SIGNAL( dataChanged() ),
			this, SLOT( updatePhaseOffsetRight() ), Qt::DirectConnection );
	connect( &m_stereoPhaseDetuningModel, SIGNAL( dataChanged() ),
			this, SLOT( updatePhaseOffsetLeft() ), Qt::DirectConnection );
	connect ( &m_useWaveTableModel, SIGNAL(dataChanged()),
			this, SLOT( updateUseWaveTable()));

	updatePhaseOffsetLeft();
	updatePhaseOffsetRight();

}

void OscillatorObject::oscUserDefWaveDblClick()
{
	auto af = gui::FileDialog::openWaveformFile();
	if( af != "" )
	{
		m_sampleBuffer = SampleBuffer::fromFile(af);
		m_userAntiAliasWaveTable = Oscillator::generateAntiAliasUserWaveTable(m_sampleBuffer.get());
		// TODO:
		//m_usrWaveBtn->setToolTip(m_sampleBuffer->audioFile());
	}
}




void OscillatorObject::updateVolume()
{
	if( m_panModel.value() >= 0.0f )
	{
		const float panningFactorLeft = 1.0f - m_panModel.value()
							/ (float)PanningRight;
		m_volumeLeft = panningFactorLeft * m_volumeModel.value() /
									100.0f;
		m_volumeRight = m_volumeModel.value() / 100.0f;
	}
	else
	{
		m_volumeLeft = m_volumeModel.value() / 100.0f;
		const float panningFactorRight = 1.0f + m_panModel.value()
							/ (float)PanningRight;
		m_volumeRight = panningFactorRight * m_volumeModel.value() /
									100.0f;
	}
}




void OscillatorObject::updateDetuningLeft()
{
	m_detuningLeft = std::exp2((m_coarseModel.value() * 100.0f + m_fineLeftModel.value()) / 1200.0f)
		/ Engine::audioEngine()->outputSampleRate();
}




void OscillatorObject::updateDetuningRight()
{
	m_detuningRight = std::exp2((m_coarseModel.value() * 100.0f + m_fineRightModel.value()) / 1200.0f)
		/ Engine::audioEngine()->outputSampleRate();
}




void OscillatorObject::updatePhaseOffsetLeft()
{
	m_phaseOffsetLeft = ( m_phaseOffsetModel.value() +
				m_stereoPhaseDetuningModel.value() ) / 360.0f;
}




void OscillatorObject::updatePhaseOffsetRight()
{
	m_phaseOffsetRight = m_phaseOffsetModel.value() / 360.0f;
}

void OscillatorObject::updateUseWaveTable()
{
	m_useWaveTable = m_useWaveTableModel.value();
}




TripleOscillator::TripleOscillator( InstrumentTrack * _instrument_track ) :
	Instrument( _instrument_track, &tripleoscillator_plugin_descriptor )
{
	for( int i = 0; i < NUM_OF_OSCILLATORS; ++i )
	{
		m_osc[i] = new OscillatorObject( this, i );

	}

	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ),
			this, SLOT( updateAllDetuning() ) );
}




void TripleOscillator::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	for( int i = 0; i < NUM_OF_OSCILLATORS; ++i )
	{
		QString is = QString::number( i );
		m_osc[i]->m_volumeModel.saveSettings( _doc, _this, "vol" + is );
		m_osc[i]->m_panModel.saveSettings( _doc, _this, "pan" + is );
		m_osc[i]->m_coarseModel.saveSettings( _doc, _this, "coarse"
									+ is );
		m_osc[i]->m_fineLeftModel.saveSettings( _doc, _this, "finel" +
									is );
		m_osc[i]->m_fineRightModel.saveSettings( _doc, _this, "finer" +
									is );
		m_osc[i]->m_phaseOffsetModel.saveSettings( _doc, _this,
							"phoffset" + is );
		m_osc[i]->m_stereoPhaseDetuningModel.saveSettings( _doc, _this,
							"stphdetun" + is );
		m_osc[i]->m_waveShapeModel.saveSettings( _doc, _this,
							"wavetype" + is );
		m_osc[i]->m_modulationAlgoModel.saveSettings( _doc, _this,
					"modalgo" + QString::number( i+1 ) );
		m_osc[i]->m_useWaveTableModel.saveSettings( _doc, _this,
					"useWaveTable" + QString::number (i+1 ) );
		_this.setAttribute( "userwavefile" + is,
					m_osc[i]->m_sampleBuffer->audioFile() );
	}
}




void TripleOscillator::loadSettings( const QDomElement & _this )
{
	for( int i = 0; i < NUM_OF_OSCILLATORS; ++i )
	{
		const QString is = QString::number( i );
		m_osc[i]->m_volumeModel.loadSettings( _this, "vol" + is );
		m_osc[i]->m_panModel.loadSettings( _this, "pan" + is );
		m_osc[i]->m_coarseModel.loadSettings( _this, "coarse" + is );
		m_osc[i]->m_fineLeftModel.loadSettings( _this, "finel" + is );
		m_osc[i]->m_fineRightModel.loadSettings( _this, "finer" + is );
		m_osc[i]->m_phaseOffsetModel.loadSettings( _this,
							"phoffset" + is );
		m_osc[i]->m_stereoPhaseDetuningModel.loadSettings( _this,
							"stphdetun" + is );
		m_osc[i]->m_waveShapeModel.loadSettings( _this, "wavetype" +
									is );
		m_osc[i]->m_modulationAlgoModel.loadSettings( _this,
					"modalgo" + QString::number( i+1 ) );
		m_osc[i]->m_useWaveTableModel.loadSettings( _this,
							"useWaveTable" + QString::number (i+1 ) );

		if (auto userWaveFile = _this.attribute("userwavefile" + is); !userWaveFile.isEmpty())
		{
			if (QFileInfo(PathUtil::toAbsolute(userWaveFile)).exists())
			{
				m_osc[i]->m_sampleBuffer = SampleBuffer::fromFile(userWaveFile);
				m_osc[i]->m_userAntiAliasWaveTable = Oscillator::generateAntiAliasUserWaveTable(m_osc[i]->m_sampleBuffer.get());
			}
			else { Engine::getSong()->collectError(QString("%1: %2").arg(tr("Sample not found"), userWaveFile)); }
		}
	}
}




QString TripleOscillator::nodeName() const
{
	return( tripleoscillator_plugin_descriptor.name );
}




void TripleOscillator::playNote( NotePlayHandle * _n,
						SampleFrame* _working_buffer )
{
	if (!_n->m_pluginData)
	{
		auto oscs_l = std::array<Oscillator*, NUM_OF_OSCILLATORS>{};
		auto oscs_r = std::array<Oscillator*, NUM_OF_OSCILLATORS>{};

		for( int i = NUM_OF_OSCILLATORS - 1; i >= 0; --i )
		{

			// the last oscs needs no sub-oscs...
			if( i == NUM_OF_OSCILLATORS - 1 )
			{
				oscs_l[i] = new Oscillator(
						&m_osc[i]->m_waveShapeModel,
						&m_osc[i]->m_modulationAlgoModel,
						_n->frequency(),
						m_osc[i]->m_detuningLeft,
						m_osc[i]->m_phaseOffsetLeft,
						m_osc[i]->m_volumeLeft );
				oscs_l[i]->setUseWaveTable(m_osc[i]->m_useWaveTable);
				oscs_r[i] = new Oscillator(
						&m_osc[i]->m_waveShapeModel,
						&m_osc[i]->m_modulationAlgoModel,
						_n->frequency(),
						m_osc[i]->m_detuningRight,
						m_osc[i]->m_phaseOffsetRight,
						m_osc[i]->m_volumeRight );
				oscs_r[i]->setUseWaveTable(m_osc[i]->m_useWaveTable);
			}
			else
			{
				oscs_l[i] = new Oscillator(
						&m_osc[i]->m_waveShapeModel,
						&m_osc[i]->m_modulationAlgoModel,
						_n->frequency(),
						m_osc[i]->m_detuningLeft,
						m_osc[i]->m_phaseOffsetLeft,
						m_osc[i]->m_volumeLeft,
						oscs_l[i + 1] );
				oscs_l[i]->setUseWaveTable(m_osc[i]->m_useWaveTable);
				oscs_r[i] = new Oscillator(
						&m_osc[i]->m_waveShapeModel,
						&m_osc[i]->m_modulationAlgoModel,
						_n->frequency(),
						m_osc[i]->m_detuningRight,
						m_osc[i]->m_phaseOffsetRight,
						m_osc[i]->m_volumeRight,
						oscs_r[i + 1] );
				oscs_r[i]->setUseWaveTable(m_osc[i]->m_useWaveTable);
			}

			oscs_l[i]->setUserWave( m_osc[i]->m_sampleBuffer );
			oscs_r[i]->setUserWave( m_osc[i]->m_sampleBuffer );
			oscs_l[i]->setUserAntiAliasWaveTable(m_osc[i]->m_userAntiAliasWaveTable);
			oscs_r[i]->setUserAntiAliasWaveTable(m_osc[i]->m_userAntiAliasWaveTable);
		}

		_n->m_pluginData = new oscPtr;
		static_cast<oscPtr *>( _n->m_pluginData )->oscLeft = oscs_l[0];
		static_cast< oscPtr *>( _n->m_pluginData )->oscRight =
								oscs_r[0];
	}

	Oscillator * osc_l = static_cast<oscPtr *>( _n->m_pluginData )->oscLeft;
	Oscillator * osc_r = static_cast<oscPtr *>( _n->m_pluginData )->oscRight;

	const f_cnt_t frames = _n->framesLeftForCurrentPeriod();
	const f_cnt_t offset = _n->noteOffset();

	osc_l->update( _working_buffer + offset, frames, 0 );
	osc_r->update( _working_buffer + offset, frames, 1 );

	applyFadeIn(_working_buffer, _n);
	applyRelease( _working_buffer, _n );
}




void TripleOscillator::deleteNotePluginData( NotePlayHandle * _n )
{
	delete static_cast<Oscillator *>( static_cast<oscPtr *>(
						_n->m_pluginData )->oscLeft );
	delete static_cast<Oscillator *>( static_cast<oscPtr *>(
						_n->m_pluginData )->oscRight );
	delete static_cast<oscPtr *>( _n->m_pluginData );
}




gui::PluginView* TripleOscillator::instantiateView( QWidget * _parent )
{
	return new gui::TripleOscillatorView( this, _parent );
}




void TripleOscillator::updateAllDetuning()
{
	for (const auto& osc : m_osc)
	{
		osc->updateDetuningLeft();
		osc->updateDetuningRight();
	}
}



namespace gui
{


class TripleOscKnob : public Knob
{
public:
	TripleOscKnob( const QString & label, QWidget * _parent ) :
			Knob( KnobType::Bright26, label, _parent, Knob::LabelRendering::LegacyFixedFontSize )
	{
	}
};

// 82, 109


TripleOscillatorView::TripleOscillatorView( Instrument * _instrument,
						QWidget * _parent ) :
	InstrumentView( _instrument, _parent )
{
	setAutoFillBackground( true );

	auto makeButton = [this]( const char * active, const char * inactive, const QString & tip ) {
		auto * btn = new PixmapButton( this, nullptr );
		btn->setActiveGraphic( PLUGIN_NAME::getIconPixmap( active ) );
		btn->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( inactive ) );
		btn->setToolTip( tip );
		return btn;
	};

	auto * mainLayout = new QVBoxLayout( this );
	mainLayout->setContentsMargins( 10, 10, 10, 10 );
	mainLayout->setSpacing( 10 );

	// Modulation button groups (oscillator 1 <- 2, oscillator 2 <- 3)
	auto * modGroup = new QGroupBox( tr( "Oscillator modulation" ), this );
	auto * modLayout = new QVBoxLayout( modGroup );
	mainLayout->addWidget( modGroup );

	struct ModBtn { const char * active; const char * inactive; const char * tip; };
	const ModBtn modBtns1[] = {
		{ "pm_active", "pm_inactive", "Modulate phase of oscillator 1 by oscillator 2" },
		{ "am_active", "am_inactive", "Modulate amplitude of oscillator 1 by oscillator 2" },
		{ "mix_active", "mix_inactive", "Mix output of oscillators 1 & 2" },
		{ "sync_active", "sync_inactive", "Synchronize oscillator 1 with oscillator 2" },
		{ "fm_active", "fm_inactive", "Modulate frequency of oscillator 1 by oscillator 2" },
	};
	const ModBtn modBtns2[] = {
		{ "pm_active", "pm_inactive", "Modulate phase of oscillator 2 by oscillator 3" },
		{ "am_active", "am_inactive", "Modulate amplitude of oscillator 2 by oscillator 3" },
		{ "mix_active", "mix_inactive", "Mix output of oscillators 2 & 3" },
		{ "sync_active", "sync_inactive", "Synchronize oscillator 2 with oscillator 3" },
		{ "fm_active", "fm_inactive", "Modulate frequency of oscillator 2 by oscillator 3" },
	};

	m_mod1BtnGrp = new AutomatableButtonGroup( this );
	auto * modRow1 = new QHBoxLayout;
	modRow1->addWidget( new QLabel( tr( "Osc 1 \u2190 Osc 2:" ), this ) );
	for( const auto & b : modBtns1 )
	{
		auto * btn = makeButton( b.active, b.inactive, tr( b.tip ) );
		m_mod1BtnGrp->addButton( btn );
		modRow1->addWidget( btn );
	}
	modRow1->addStretch( 1 );
	modLayout->addLayout( modRow1 );

	m_mod2BtnGrp = new AutomatableButtonGroup( this );
	auto * modRow2 = new QHBoxLayout;
	modRow2->addWidget( new QLabel( tr( "Osc 2 \u2190 Osc 3:" ), this ) );
	for( const auto & b : modBtns2 )
	{
		auto * btn = makeButton( b.active, b.inactive, tr( b.tip ) );
		m_mod2BtnGrp->addButton( btn );
		modRow2->addWidget( btn );
	}
	modRow2->addStretch( 1 );
	modLayout->addLayout( modRow2 );

	for( int i = 0; i < NUM_OF_OSCILLATORS; ++i )
	{
		auto * grp = new QGroupBox( tr( "Oscillator %1" ).arg( i + 1 ), this );
		auto * row = new QHBoxLayout( grp );
		row->setSpacing( 10 );
		mainLayout->addWidget( grp );

		// setup volume-knob
		auto vk = new VolumeKnob(KnobType::Bright26, tr("VOL"), this, Knob::LabelRendering::LegacyFixedFontSize);
		vk->setHintText( tr( "Osc %1 volume:" ).arg(
							 i+1 ), "%" );

		// setup panning-knob
		Knob * pk = new TripleOscKnob( tr( "PAN" ), this );
		pk->setHintText( tr("Osc %1 panning:").arg( i + 1 ), "" );

		// setup coarse-knob
		Knob * ck = new TripleOscKnob( tr( "COARSE" ), this );
		ck->setHintText( tr( "Osc %1 coarse detuning:" ).arg( i + 1 )
						 , " " + tr( "semitones" ) );

		// setup knob for left fine-detuning
		Knob * flk = new TripleOscKnob( tr( "FINE L" ), this );
		flk->setHintText( tr( "Osc %1 fine detuning left:" ).
						  arg( i + 1 ),
						  " " + tr( "cents" ) );

		// setup knob for right fine-detuning
		Knob * frk = new TripleOscKnob( tr( "FINE R" ), this );
		frk->setHintText( tr( "Osc %1 fine detuning right:" ).
						  arg( i + 1 ),
						  " " + tr( "cents" ) );

		// setup phase-offset-knob
		Knob * pok = new TripleOscKnob( tr( "PHASE" ), this );
		pok->setHintText( tr( "Osc %1 phase-offset:" ).
						  arg( i + 1 ),
						  " " + tr( "degrees" ) );

		// setup stereo-phase-detuning-knob
		Knob * spdk = new TripleOscKnob( tr( "DETUNE" ), this );
		spdk->setHintText( tr("Osc %1 stereo phase-detuning:" ).
						arg( i + 1 ),
						" " + tr( "degrees" ) );

		row->addWidget( vk );
		row->addWidget( pk );
		row->addWidget( ck );
		row->addWidget( flk );
		row->addWidget( frk );
		row->addWidget( pok );
		row->addWidget( spdk );
		row->addSpacing( 14 );

		auto uwt = makeButton( "wavetable_active", "wavetable_inactive",
			tr( "Use alias-free wavetable oscillators." ) );
		uwt->setCheckable( true );
		row->addWidget( uwt );

		struct ShapeBtn { const char * active; const char * inactive; const char * tip; };
		const ShapeBtn shapeBtns[] = {
			{ "sin_shape_active", "sin_shape_inactive", "Sine wave" },
			{ "triangle_shape_active", "triangle_shape_inactive", "Triangle wave" },
			{ "saw_shape_active", "saw_shape_inactive", "Saw wave" },
			{ "square_shape_active", "square_shape_inactive", "Square wave" },
			{ "moog_saw_shape_active", "moog_saw_shape_inactive", "Moog-like saw wave" },
			{ "exp_shape_active", "exp_shape_inactive", "Exponential wave" },
			{ "white_noise_shape_active", "white_noise_shape_inactive", "White noise" },
			{ "usr_shape_active", "usr_shape_inactive", "User-defined wave" },
		};

		auto wsbg = new AutomatableButtonGroup(this);
		PixmapButton * uwb = nullptr;
		for( const auto & b : shapeBtns )
		{
			auto * btn = makeButton( b.active, b.inactive, tr( b.tip ) );
			wsbg->addButton( btn );
			row->addWidget( btn );
			if( std::strcmp( b.active, "usr_shape_active" ) == 0 )
			{
				uwb = btn;
			}
		}
		row->addStretch( 1 );

		m_oscKnobs[i] = OscillatorKnobs( vk, pk, ck, flk, frk, pok,
							spdk, uwb, wsbg, uwt );
	}

	mainLayout->addStretch( 1 );
}



void TripleOscillatorView::modelChanged()
{
	auto t = castModel<TripleOscillator>();
	m_mod1BtnGrp->setModel( &t->m_osc[0]->m_modulationAlgoModel );
	m_mod2BtnGrp->setModel( &t->m_osc[1]->m_modulationAlgoModel );

	for( int i = 0; i < NUM_OF_OSCILLATORS; ++i )
	{
		m_oscKnobs[i].m_volKnob->setModel(
					&t->m_osc[i]->m_volumeModel );
		m_oscKnobs[i].m_panKnob->setModel(
					&t->m_osc[i]->m_panModel );
		m_oscKnobs[i].m_coarseKnob->setModel(
					&t->m_osc[i]->m_coarseModel );
		m_oscKnobs[i].m_fineLeftKnob->setModel(
					&t->m_osc[i]->m_fineLeftModel );
		m_oscKnobs[i].m_fineRightKnob->setModel(
					&t->m_osc[i]->m_fineRightModel );
		m_oscKnobs[i].m_phaseOffsetKnob->setModel(
					&t->m_osc[i]->m_phaseOffsetModel );
		m_oscKnobs[i].m_stereoPhaseDetuningKnob->setModel(
				&t->m_osc[i]->m_stereoPhaseDetuningModel );
		m_oscKnobs[i].m_waveShapeBtnGrp->setModel(
					&t->m_osc[i]->m_waveShapeModel );
		m_oscKnobs[i].m_multiBandWaveTableButton->setModel(
					&t->m_osc[i]->m_useWaveTableModel );

		connect( m_oscKnobs[i].m_userWaveButton,
						SIGNAL( doubleClicked() ),
				t->m_osc[i], SLOT( oscUserDefWaveDblClick() ) );
	}
}


} // namespace gui


extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model* model, void * )
{
	return new TripleOscillator( static_cast<InstrumentTrack *>( model ) );
}

}



} // namespace lmms
