/*
 * SongEditor.cpp - basic window for song-editing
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

#include "SongEditor.h"

#include <cmath>

#include <QAction>
#include <QDomElement>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMdiArea>
#include <QPushButton>
#include <QScrollBar>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QTimeLine>

#include <algorithm>

#include "ActionGroup.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableSlider.h"
#include "ClipView.h"
#include "ComboBox.h"
#include "ConfigManager.h"
#include "CPULoadWidget.h"
#include "CavaVisualizerWidget.h"
#include "DeprecationHelper.h"
#include "embed.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "LcdSpinBox.h"
#include "PluginFactory.h"
#include "MainWindow.h"
#include "MeterDialog.h"
#include "Oscilloscope.h"
#include "PianoRoll.h"
#include "PositionLine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "SubWindow.h"
#include "TextFloat.h"
#include "TimeDisplayWidget.h"
#include "TimeLineWidget.h"
#include "Track.h"
#include "TrackView.h"

namespace lmms::gui
{

namespace
{

constexpr int MIN_PIXELS_PER_BAR = 4;
constexpr int MAX_PIXELS_PER_BAR = 400;
constexpr int ZOOM_STEPS = 200;

constexpr std::array SNAP_SIZES{8.f, 4.f, 2.f, 1.f, 1/2.f, 1/4.f, 1/8.f, 1/16.f};
constexpr std::array PROPORTIONAL_SNAP_SIZES{64.f, 32.f, 16.f, 8.f, 4.f, 2.f, 1.f, 1/2.f, 1/4.f, 1/8.f, 1/16.f, 1/32.f, 1/64.f};

}



SongEditor::SongEditor( Song * song ) :
	TrackContainerView( song ),
	m_song( song ),
	m_zoomingModel(new IntModel(calculateZoomSliderValue(DEFAULT_PIXELS_PER_BAR), 0, ZOOM_STEPS, nullptr, tr("Zoom"))),
	m_snappingModel(new ComboBoxModel()),
	m_proportionalSnap( false ),
	m_scrollBack( false ),
	m_smoothScroll( ConfigManager::inst()->value( "ui", "smoothscroll" ).toInt() ),
	m_mode(EditMode::Draw),
	m_origin(),
	m_scrollPos(),
	m_mousePos(),
	m_rubberBandStartTrackview(0),
	m_rubberbandStartTimePos(0),
	m_rubberbandPixelsPerBar(DEFAULT_PIXELS_PER_BAR),
	m_selectRegion(false)
{
	// Set up timeline
	m_timeLine = new TimeLineWidget(trackHeadWidth(), 32, pixelsPerBar(),
		m_song->getTimeline(Song::PlayMode::Song),
		m_currentPosition, this
	);
	connect(this, &TrackContainerView::positionChanged, m_timeLine, qOverload<>(&QWidget::update));
	connect(m_timeLine->timeline(), &Timeline::positionChanged, this, &SongEditor::updatePosition);
	// Refresh the playhead line on the GUI tick from the latest
	// timeline position. The positionChanged connection above is
	// direct (Timeline lives on the GUI thread), so its slot runs
	// on the audio thread during rendering; the resulting widget
	// moves only reach the screen in bursts. Polling the latest
	// position at vsync rate keeps motion uniform (intermediate
	// ticks between polls are simply skipped - latest wins).
	connect( getGUI()->mainWindow(), &MainWindow::periodicUpdate, this, [this]() {
		if( m_song->isPlaying() && m_song->playMode() == Song::PlayMode::Song )
		{
			updatePositionLine();
		}
	} );
	connect( m_timeLine, SIGNAL(regionSelectedFromPixels(int,int)),
			this, SLOT(selectRegionFromPixels(int,int)));
	connect( m_timeLine, SIGNAL(selectionFinished()),
			 this, SLOT(stopRubberBand()));
	connect(this, &TrackContainerView::trackHeadWidthChanged, m_timeLine, [this](int width){ m_timeLine->setXOffset(width); });
	connect(this, &TrackContainerView::trackHeadWidthChanged, this, &SongEditor::updatePositionLine);

	// when tracks realign, adjust height of position line
	connect(this, &TrackContainerView::tracksRealigned, this, &SongEditor::updatePositionLine);

	m_positionLine = new PositionLine(this, Song::PlayMode::Song);
	static_cast<QVBoxLayout *>( layout() )->insertWidget( 1, m_timeLine );

	connect( m_song, SIGNAL(playbackStateChanged()),
			 m_positionLine, SLOT(update()));

	// When zoom changes, update position line
	// But we must convert pixels per bar to a zoom factor where 1.0 is 100%
	connect(this, &SongEditor::pixelsPerBarChanged, m_positionLine,
		[this]() {
			m_positionLine->zoomChange(pixelsPerBar() / float(DEFAULT_PIXELS_PER_BAR));
			updatePositionLine();
		});

	// Ensure loop markers snap to same increments as clips. Zoom & proportional
	// snap changes are handled in zoomingChanged() and toggleProportionalSnap()
	connect(m_snappingModel, &ComboBoxModel::dataChanged,
		[this]() { m_timeLine->setSnapSize(getSnapSize()); });


	// add some essential widgets to global tool-bar as one compact
	// cluster: tempo (editable), playback position readout and
	// time signature (editable), side by side in a single column
	// spanning both toolbar rows
	QWidget * tb = getGUI()->mainWindow()->toolBar();

	getGUI()->mainWindow()->addToolBarSeparator();

	auto * transportCluster = new QWidget( tb );
	transportCluster->setObjectName( QStringLiteral( "transportCluster" ) );
	auto * tcLayout = new QHBoxLayout( transportCluster );
	tcLayout->setContentsMargins( 0, 0, 0, 0 );
	tcLayout->setSpacing( 6 );

	m_tempoSpinBox = new LcdSpinBox( 3, transportCluster, tr( "Tempo" ) );
	m_tempoSpinBox->setModel( &m_song->m_tempoModel );
	m_tempoSpinBox->setLabel( tr( "TEMPO" ) );
	m_tempoSpinBox->setToolTip(tr("Tempo in BPM"));
	tcLayout->addWidget( m_tempoSpinBox, 0, Qt::AlignVCenter );

	tcLayout->addWidget( new TimeDisplayWidget( transportCluster ), 0, Qt::AlignVCenter );

	m_timeSigDisplay = new MeterDialog( transportCluster, true );
	m_timeSigDisplay->setModel( &m_song->m_timeSigModel );
	tcLayout->addWidget( m_timeSigDisplay, 0, Qt::AlignVCenter );

	getGUI()->mainWindow()->addWidgetToToolBar( transportCluster, -1 );

	getGUI()->mainWindow()->addToolBarSeparator();

	auto master_vol_lbl = new QLabel(tb);
	master_vol_lbl->setPixmap( embed::getIconPixmap( "master_volume" ) );

	m_masterVolumeSlider = new AutomatableSlider( tb,
							tr( "Master volume" ) );
	m_masterVolumeSlider->setModel( &m_song->m_masterVolumeModel );
	m_masterVolumeSlider->setOrientation( Qt::Vertical );
	m_masterVolumeSlider->setPageStep( 1 );
	m_masterVolumeSlider->setTickPosition( QSlider::TicksLeft );
	m_masterVolumeSlider->setFixedSize( 26, 60 );
	m_masterVolumeSlider->setTickInterval( 50 );
	m_masterVolumeSlider->setToolTip(tr("Master volume"));

	connect( m_masterVolumeSlider, SIGNAL(logicValueChanged(int)), this,
			SLOT(setMasterVolume(int)));
	connect( m_masterVolumeSlider, SIGNAL(sliderPressed()), this,
			SLOT(showMasterVolumeFloat()));
	connect( m_masterVolumeSlider, SIGNAL(logicSliderMoved(int)), this,
			SLOT(updateMasterVolumeFloat(int)));
	connect( m_masterVolumeSlider, SIGNAL(sliderReleased()), this,
			SLOT(hideMasterVolumeFloat()));

	m_mvsStatus = new TextFloat;
	m_mvsStatus->setTitle(tr("Master volume"));
	m_mvsStatus->setPixmap(embed::getIconPixmap("master_volume"));

	getGUI()->mainWindow()->addWidgetToToolBar( master_vol_lbl );
	getGUI()->mainWindow()->addWidgetToToolBar( m_masterVolumeSlider );


	getGUI()->mainWindow()->addToolBarSeparator();

	auto master_pitch_lbl = new QLabel(tb);
	master_pitch_lbl->setPixmap( embed::getIconPixmap( "master_pitch" ) );
	master_pitch_lbl->setFixedHeight( 64 );

	m_masterPitchSlider = new AutomatableSlider( tb, tr( "Global transposition" ) );
	m_masterPitchSlider->setModel( &m_song->m_masterPitchModel );
	m_masterPitchSlider->setOrientation( Qt::Vertical );
	m_masterPitchSlider->setPageStep( 1 );
	m_masterPitchSlider->setTickPosition( QSlider::TicksLeft );
	m_masterPitchSlider->setFixedSize( 26, 60 );
	m_masterPitchSlider->setTickInterval( 12 );
	m_masterPitchSlider->setToolTip(tr("Global transposition"));
	connect( m_masterPitchSlider, SIGNAL(logicValueChanged(int)), this,
			SLOT(setMasterPitch(int)));
	connect( m_masterPitchSlider, SIGNAL(sliderPressed()), this,
			SLOT(showMasterPitchFloat()));
	connect( m_masterPitchSlider, SIGNAL(logicSliderMoved(int)), this,
			SLOT(updateMasterPitchFloat(int)));
	connect( m_masterPitchSlider, SIGNAL(sliderReleased()), this,
			SLOT(hideMasterPitchFloat()));

	m_mpsStatus = new TextFloat;
	m_mpsStatus->setTitle( tr( "Global transposition" ) );
	m_mpsStatus->setPixmap( embed::getIconPixmap( "master_pitch" ) );

	getGUI()->mainWindow()->addWidgetToToolBar( master_pitch_lbl );
	getGUI()->mainWindow()->addWidgetToToolBar( m_masterPitchSlider );

	getGUI()->mainWindow()->addToolBarSeparator();

	// create widget for oscilloscope- and cpu-load-widget
	auto vc_w = new QWidget(tb);
	auto vcw_layout = new QVBoxLayout(vc_w);
	vcw_layout->setContentsMargins(0, 0, 0, 0);
	vcw_layout->setSpacing( 0 );

	vcw_layout->addStretch();
	vcw_layout->addWidget( new Oscilloscope( vc_w ) );

	vcw_layout->addWidget( new CPULoadWidget( vc_w ) );
	vcw_layout->addStretch();

	getGUI()->mainWindow()->addWidgetToToolBar( vc_w );

	// CAVA spectrum visualizer after the CPU monitor (external
	// cava process; hidden when disabled or unavailable)
	m_cavaWidget = new CavaVisualizerWidget( tb );
	getGUI()->mainWindow()->addWidgetToToolBar( m_cavaWidget );
	m_cavaWidget->setVisible(
		CavaVisualizerWidget::cavaAvailable()
		&& ConfigManager::inst()->value( "ui", "cavaenabled", "1" ).toInt() );

	static_cast<QVBoxLayout *>( layout() )->insertWidget( 0, m_timeLine );

	m_leftRightScroll = new QScrollBar( Qt::Horizontal, this );
	m_leftRightScroll->setMinimum(0);
	m_leftRightScroll->setMaximum(0);
	m_leftRightScroll->setSingleStep(1);
	m_leftRightScroll->setPageStep(20 * TimePos::ticksPerBar());
	static_cast<QVBoxLayout *>( layout() )->addWidget( m_leftRightScroll );
	connect( m_leftRightScroll, SIGNAL(valueChanged(int)),
					this, SLOT(scrolled(int)));
	connect( m_song, SIGNAL(lengthChanged(int)),
			this, SLOT(updateScrollBar(int)));
	connect(m_leftRightScroll, SIGNAL(valueChanged(int)),this, SLOT(updateRubberband()));
	connect(contentWidget()->verticalScrollBar(), SIGNAL(valueChanged(int)),this, SLOT(updateRubberband()));
	connect(m_timeLine, SIGNAL(selectionFinished()), this, SLOT(stopSelectRegion()));


	// Set up zooming model
	m_zoomingModel->setParent(this);
	m_zoomingModel->setJournalling(false);
	connect(m_zoomingModel, SIGNAL(dataChanged()), this, SLOT(zoomingChanged()));
	m_zoomingModel->setInitValue(ConfigManager::inst()->value("ui","songeditorzoom",QString::number(calculateZoomSliderValue(DEFAULT_PIXELS_PER_BAR))).toInt());


	// Set up snapping model
	m_snappingModel->setParent(this);
	for (float bars : SNAP_SIZES)
	{
		if (bars > 1.0f)
		{
			m_snappingModel->addItem(QString("%1 Bars").arg(bars));
		}
		else if (bars == 1.0f)
		{
			m_snappingModel->addItem( "1 Bar" );
		}
		else
		{
			m_snappingModel->addItem(QString("1/%1 Bar").arg(1 / bars));
		}
	}
	// Free mode last so saved snap indices stay valid
	m_snappingModel->addItem( tr( "Free" ) );
	m_snappingModel->setInitValue(ConfigManager::inst()->value("ui", "songeditorsnap", QString::number(m_snappingModel->findText( "1/4 Bar" ))).toInt());

	setFocusPolicy( Qt::StrongFocus );
	setFocus();
}

SongEditor::~SongEditor()
{
	ConfigManager::inst()->setValue("ui", "songeditorzoom", QString::number(m_zoomingModel->value()));
	ConfigManager::inst()->setValue("ui", "songeditorsnap", QString::number(m_snappingModel->value()));
}


void SongEditor::saveSettings( QDomDocument& doc, QDomElement& element )
{
	MainWindow::saveWidgetState( parentWidget(), element );
	element.setAttribute("trackheadwidth", trackHeadWidth());
}

void SongEditor::loadSettings( const QDomElement& element )
{
	MainWindow::restoreWidgetState(parentWidget(), element);
	setTrackHeadWidth(element.attribute("trackheadwidth", QString::number(trackHeadWidth())).toInt());
}




float SongEditor::getSnapSize() const
{
	// Free mode (last combo entry): snap to a single tick so
	// clips can be placed/stretched anywhere, like Piano Roll.
	// Overrides proportional snap.
	if( m_snappingModel->value() >= static_cast<int>( SNAP_SIZES.size() ) )
	{
		return 1.0f / static_cast<float>( TimePos::ticksPerBar() );
	}

	float snapSize = SNAP_SIZES[m_snappingModel->value()];

	// If proportional snap is on, we snap to finer values when zoomed in
	if (m_proportionalSnap)
	{
		// Finds the closest available snap size
		const float optimalSize = snapSize * DEFAULT_PIXELS_PER_BAR / pixelsPerBar();
		return *std::ranges::min_element(PROPORTIONAL_SNAP_SIZES, {},
			[optimalSize](float v) { return std::abs(v - optimalSize); });
	}

	return snapSize;
}

QString SongEditor::getSnapSizeString() const
{
	if( m_snappingModel->value() >= static_cast<int>( SNAP_SIZES.size() ) )
	{
		return tr( "Free" );
	}

	float bars = getSnapSize();

	if (bars < 1)
	{
		return QString(tr("1/%1 Bar")).arg(round(1 / bars));
	}
	else if (bars >= 2)
	{
		return QString(tr("%1 Bars")).arg(bars);
	}
	else
	{
		return QString("1 Bar");
	}
}

void SongEditor::scrolled( int new_pos )
{
	update();
	emit positionChanged(m_currentPosition = TimePos(new_pos));
	updatePositionLine();
}




void SongEditor::selectRegionFromPixels(int xStart, int xEnd)
{
	if (!m_selectRegion)
	{
		m_selectRegion = true;

		//deselect all clips
		for (auto &it : findChildren<selectableObject *>()) { it->setSelected(false); }

		rubberBand()->setEnabled(true);
		rubberBand()->show();

		//we save the position of scrollbars, mouse position and zooming level
		m_origin = QPoint(xStart, 0);
		m_scrollPos = QPoint(m_leftRightScroll->value(), contentWidget()->verticalScrollBar()->value());
		m_rubberbandPixelsPerBar = pixelsPerBar();

		//calculate the song position where the mouse was clicked
		m_rubberbandStartTimePos = TimePos((xStart - trackHeadWidth())
											/ pixelsPerBar() * TimePos::ticksPerBar())
											+ m_currentPosition;
		m_rubberBandStartTrackview = 0;
	}
	//the current mouse position within the borders of song editor
	m_mousePos = QPoint(qMax(trackHeadWidth(), qMin(xEnd, width()))
						, std::numeric_limits<int>::max());
	updateRubberband();
}




void SongEditor::stopSelectRegion()
{
	m_selectRegion = false;
}




void SongEditor::updateRubberband()
{
	if (rubberBandActive())
	{
		int originX = m_origin.x();

		//take care of the zooming
		if (m_rubberbandPixelsPerBar != pixelsPerBar())
		{
			originX = trackHeadWidth() + (originX - trackHeadWidth()) * pixelsPerBar() / m_rubberbandPixelsPerBar;
		}

		//take care of the scrollbar position
		int hs = (m_leftRightScroll->value() - m_scrollPos.x()) * pixelsPerBar() / TimePos::ticksPerBar();
		int vs = contentWidget()->verticalScrollBar()->value() - m_scrollPos.y();

		//the adjusted origin point
		QPoint origin = QPoint(qMax(originX - hs, trackHeadWidth()), m_origin.y() - vs);

		//paint the rubber band rect
		rubberBand()->setGeometry(QRect(origin,
										contentWidget()->mapFromParent(QPoint(m_mousePos.x(), m_mousePos.y()))
										).normalized());

		//the index of the TrackView the mouse is hover
		int rubberBandTrackview = trackIndexFromSelectionPoint(m_mousePos.y());

		//the time position the mouse is hover
		TimePos rubberbandTimePos = TimePos((qMin(m_mousePos.x(), width()) - trackHeadWidth())
											  / pixelsPerBar() * TimePos::ticksPerBar())
											  + m_currentPosition;

		//are clips in the rect of selection?
		for (auto &it : findChildren<selectableObject *>())
		{
			auto clip = dynamic_cast<ClipView*>(it);
			if (clip)
			{
				auto indexOfTrackView = trackViews().indexOf(clip->getTrackView());
				bool isBeetweenRubberbandViews = indexOfTrackView >= qMin(m_rubberBandStartTrackview, rubberBandTrackview)
											  && indexOfTrackView <= qMax(m_rubberBandStartTrackview, rubberBandTrackview);
				bool isBeetweenRubberbandTimePos = clip->getClip()->endPosition() >= qMin(m_rubberbandStartTimePos, rubberbandTimePos)
											  && clip->getClip()->startPosition() <= qMax(m_rubberbandStartTimePos, rubberbandTimePos);
				it->setSelected(isBeetweenRubberbandViews && isBeetweenRubberbandTimePos);
			}
		}
	}
}




void SongEditor::setEditMode( EditMode mode )
{
	m_mode = mode;
}

void SongEditor::setEditModeDraw()
{
	setEditMode(EditMode::Draw);
}

void SongEditor::setEditModeKnife()
{
	setEditMode(EditMode::Knife);
}

void SongEditor::setEditModeSelect()
{
	setEditMode(EditMode::Select);
}

void SongEditor::toggleProportionalSnap()
{
	m_proportionalSnap = !m_proportionalSnap;
	m_timeLine->setSnapSize(getSnapSize());

	emit proportionalSnapChanged();
}




void SongEditor::keyPressEvent( QKeyEvent * ke )
{
	bool isShiftPressed = ke->modifiers() & Qt::ShiftModifier;
	if( isShiftPressed &&
						( ke->key() == Qt::Key_Insert || ke->key() == Qt::Key_Enter || ke->key() == Qt::Key_Return ) )
	{
		m_song->insertBar();
	}
	else if( isShiftPressed &&
						( ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace ) )
	{
		m_song->removeBar();
	}
	else if( ke->key() == Qt::Key_Left )
	{
		tick_t t = m_song->getPlayPos(Song::PlayMode::Song).getTicks() - TimePos::ticksPerBar();
		if( t >= 0 )
		{
			m_song->setPlayPos( t, Song::PlayMode::Song );
			if (!m_song->isPlaying()) { m_song->setPlayPos(t, Song::PlayMode::None); }
		}
	}
	else if( ke->key() == Qt::Key_Right )
	{
		tick_t t = m_song->getPlayPos(Song::PlayMode::Song).getTicks() + TimePos::ticksPerBar();
		if( t < MaxSongLength )
		{
			m_song->setPlayPos( t, Song::PlayMode::Song );
			if (!m_song->isPlaying()) { m_song->setPlayPos(t, Song::PlayMode::None); }
		}
	}
	else if( ke->key() == Qt::Key_Home )
	{
		m_song->setPlayPos( 0, Song::PlayMode::Song );
		if (!m_song->isPlaying()) { m_song->setPlayPos(0, Song::PlayMode::None); }
	}
	else if( ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace )
	{
		QVector<selectableObject *> so = selectedObjects();
		for (const auto& selectedClip : so)
		{
			auto clipv = dynamic_cast<ClipView*>(selectedClip);
			clipv->remove();
		}
	}
	else if( ke->key() == Qt::Key_A && ke->modifiers() & Qt::ControlModifier )
	{
		selectAllClips( !isShiftPressed );
	}
	else if( ke->key() == Qt::Key_Escape )
	{
		selectAllClips( false );
	}
	else if (ke->key() == Qt::Key_0 && ke->modifiers() & Qt::ControlModifier)
	{
		m_zoomingModel->reset();
	}
	else
	{
		QWidget::keyPressEvent(ke);
	}
}



void SongEditor::adjustLeftRightScoll(int value)
{
	m_leftRightScroll->setValue(m_leftRightScroll->value()
						- value * DEFAULT_PIXELS_PER_BAR / pixelsPerBar());
}


void SongEditor::wheelEvent( QWheelEvent * we )
{
	const auto posX = we->position().toPoint().x();
	if ((we->modifiers() & Qt::ControlModifier) && (posX > trackHeadWidth()))
	{
		int x = posX - trackHeadWidth();
		// tick based on the mouse x-position where the scroll wheel was used
		int tick = x / pixelsPerBar() * TimePos::ticksPerBar();

		// move zoom slider (pixelsPerBar will change automatically)
		int step = we->modifiers() & Qt::ShiftModifier ? 1 : 5;
		// when Alt is pressed, wheelEvent returns delta for x coordinate (mimics horizontal mouse wheel)
		const int delta = we->angleDelta().y() + we->angleDelta().x();
		if (delta == 0) { return; }
		int direction = delta > 0 ? 1 : -1;
		m_zoomingModel->incValue(step * direction);

		// scroll to zooming around cursor's tick
		int newTick = static_cast<int>(x / pixelsPerBar() * TimePos::ticksPerBar());
		m_leftRightScroll->setValue(m_leftRightScroll->value() + tick - newTick);

		// update timeline
		m_timeLine->setPixelsPerBar(pixelsPerBar());
		// and make sure, all Clip's are resized and relocated
		realignTracks();
	}

	// FIXME: Reconsider if determining orientation is necessary in Qt6.
	else if (std::abs(we->angleDelta().x()) > std::abs(we->angleDelta().y())) // scrolling is horizontal
	{
		adjustLeftRightScoll(we->angleDelta().x());
	}
	else if (we->modifiers() & Qt::ShiftModifier)
	{
		adjustLeftRightScoll(we->angleDelta().y());
	}
	else
	{
		we->ignore();
		return;
	}
	we->accept();
}




void SongEditor::mousePressEvent(QMouseEvent *me)
{
	const auto pos = position(me);
	
	if (allowRubberband())
	{
		//we save the position of scrollbars, mouse position and zooming level
		m_scrollPos = QPoint(m_leftRightScroll->value(), contentWidget()->verticalScrollBar()->value());
		m_origin = contentWidget()->mapFromParent(pos);
		m_rubberbandPixelsPerBar = pixelsPerBar();

		//paint the rubberband
		rubberBand()->setEnabled(true);
		rubberBand()->setGeometry(QRect(m_origin, QSize()));
		rubberBand()->show();

		//the trackView(index) and the time position where the mouse was clicked
		m_rubberBandStartTrackview = trackIndexFromSelectionPoint(pos.y());
		m_rubberbandStartTimePos = TimePos((pos.x() - trackHeadWidth())
											/ pixelsPerBar() * TimePos::ticksPerBar())
											+ m_currentPosition;
	}
	QWidget::mousePressEvent(me);
}




void SongEditor::mouseMoveEvent(QMouseEvent *me)
{
	m_mousePos = position(me);
	updateRubberband();
	QWidget::mouseMoveEvent(me);
}




void SongEditor::mouseReleaseEvent(QMouseEvent *me)
{
	rubberBand()->hide();
	rubberBand()->setEnabled(false);
	QWidget::mouseReleaseEvent(me);
}




void SongEditor::setMasterVolume( int new_val )
{
	updateMasterVolumeFloat( new_val );

	if (!m_mvsStatus->isVisible() && !m_song->m_loadingProject
					&& m_masterVolumeSlider->showStatus() )
	{
		m_mvsStatus->moveGlobal(m_masterVolumeSlider,
			QPoint( m_masterVolumeSlider->width() + 2, -2 ) );
		m_mvsStatus->setVisibilityTimeOut(1000);
	}
	Engine::audioEngine()->setMasterGain( new_val / 100.0f );
}




void SongEditor::showMasterVolumeFloat( void )
{
	m_mvsStatus->moveGlobal(m_masterVolumeSlider,
			QPoint( m_masterVolumeSlider->width() + 2, -2 ) );
	m_mvsStatus->show();
	updateMasterVolumeFloat( m_song->m_masterVolumeModel.value() );
}




void SongEditor::updateMasterVolumeFloat( int new_val )
{
	m_mvsStatus->setText(tr("Value: %1%").arg(new_val));
}




void SongEditor::hideMasterVolumeFloat( void )
{
	m_mvsStatus->hide();
}




void SongEditor::setMasterPitch( int new_val )
{
	updateMasterPitchFloat( new_val );
	if( m_mpsStatus->isVisible() == false && m_song->m_loadingProject == false
					&& m_masterPitchSlider->showStatus() )
	{
		m_mpsStatus->moveGlobal( m_masterPitchSlider,
			QPoint( m_masterPitchSlider->width() + 2, -2 ) );
		m_mpsStatus->setVisibilityTimeOut( 1000 );
	}
}




void SongEditor::showMasterPitchFloat( void )
{
	m_mpsStatus->moveGlobal( m_masterPitchSlider,
			QPoint( m_masterPitchSlider->width() + 2, -2 ) );
	m_mpsStatus->show();
	updateMasterPitchFloat( m_song->m_masterPitchModel.value() );
}




void SongEditor::updateMasterPitchFloat( int new_val )
{
	m_mpsStatus->setText( tr( "Value: %1 keys").arg( new_val ) );

}




void SongEditor::hideMasterPitchFloat( void )
{
	m_mpsStatus->hide();
}




void SongEditor::updateScrollBar(int len)
{
	m_leftRightScroll->setMaximum(len * TimePos::ticksPerBar());
}




static inline void animateScroll( QScrollBar *scrollBar, int newVal, bool smoothScroll )
{
	if( smoothScroll == false )
	{
		scrollBar->setValue( newVal );
	}
	else
	{
		// do smooth scroll animation using QTimeLine
		auto t = scrollBar->findChild<QTimeLine*>();
		if( t == nullptr )
		{
			t = new QTimeLine( 600, scrollBar );
			t->setFrameRange( scrollBar->value(), newVal );
			t->connect( t, SIGNAL(finished()), SLOT(deleteLater()));

			scrollBar->connect( t, SIGNAL(frameChanged(int)), SLOT(setValue(int)));

			t->start();
		}
		else
		{
			// smooth scrolling is still active, therefore just update the end frame
			t->setEndFrame( newVal );
		}
	}
}




void SongEditor::updatePosition()
{
	const TimePos& t = m_timeLine->timeline()->pos();
	if ((m_song->isPlaying() && m_song->m_playMode == Song::PlayMode::Song)
							|| m_scrollBack)
	{
		m_smoothScroll = ConfigManager::inst()->value( "ui", "smoothscroll" ).toInt();
		const int w = width() - trackHeadWidth()
							- contentWidget()->verticalScrollBar()->width(); // width of right scrollbar
		
		if (m_timeLine->autoScroll() == TimeLineWidget::AutoScrollState::Stepped)
		{
			const auto nextPosition = m_currentPosition + w * TimePos::ticksPerBar() / pixelsPerBar();
			if (t > nextPosition || t < m_currentPosition) 
			{
				animateScroll(m_leftRightScroll, t.getTicks(), m_smoothScroll);
			}
		}
		else if (m_timeLine->autoScroll() == TimeLineWidget::AutoScrollState::Continuous)
		{
			m_leftRightScroll->setValue(std::max(t.getTicks() - w * TimePos::ticksPerBar() / pixelsPerBar() / 2, 0.0f));
		}
		m_scrollBack = false;
	}

	updatePositionLine();
}




void SongEditor::updatePositionLine()
{
	const int x = m_timeLine->markerX(m_timeLine->timeline()->pos());
	if (x >= trackHeadWidth() - 1)
	{
		m_positionLine->show();
		m_positionLine->move( x-( m_positionLine->width() - 1 ), m_timeLine->height() );
	}
	else
	{
		m_positionLine->hide();
	}

	m_positionLine->setFixedHeight(totalHeightOfTracks());
}




int SongEditor::calculatePixelsPerBar() const
{
	// What we need to raise 2 by to get MIN_PIXELS_PER_BAR and MAX_PIXELS_PER_BAR
	static const double minExp = std::log2(MIN_PIXELS_PER_BAR);
	static const double maxExp = std::log2(MAX_PIXELS_PER_BAR);
	static const double stepsInv = 1 / static_cast<double>(ZOOM_STEPS) * (maxExp - minExp);
	double exponent = m_zoomingModel->value() * stepsInv + minExp;

	double ppb = std::exp2(exponent);

	return static_cast<int>(std::round(ppb));
}




int SongEditor::calculateZoomSliderValue(int pixelsPerBar) const
{
	// What we need to raise 2 by to get MIN_PIXELS_PER_BAR and MAX_PIXELS_PER_BAR
	static const double minExp = std::log2(MIN_PIXELS_PER_BAR);
	static const double maxExp = std::log2(MAX_PIXELS_PER_BAR);
	double exponent = std::log2(pixelsPerBar);

	double sliderValue = (exponent - minExp) / (maxExp - minExp) * ZOOM_STEPS;

	return static_cast<int>(std::round(sliderValue));
}




void SongEditor::zoomingChanged()
{
	int ppb = calculatePixelsPerBar();
	setPixelsPerBar(ppb);

	m_timeLine->setPixelsPerBar(ppb);
	realignTracks();
	updateRubberband();
	m_timeLine->setSnapSize(getSnapSize());

	emit pixelsPerBarChanged(ppb);
}


void SongEditor::selectAllClips( bool select )
{
	QVector<selectableObject *> so = select ? rubberBand()->selectableObjects() : rubberBand()->selectedObjects();
	for( int i = 0; i < so.count(); ++i )
	{
		so.at(i)->setSelected( select );
	}
}




bool SongEditor::allowRubberband() const
{
	return m_mode == EditMode::Select;
}




bool SongEditor::knifeMode() const
{
	return m_mode == EditMode::Knife;
}




int SongEditor::trackIndexFromSelectionPoint(int yPos)
{
	const TrackView * tv = trackViewAt(yPos - m_timeLine->height());
	return tv ? indexOfTrackView(tv)
			  : yPos < m_timeLine->height() ? 0
											: trackViews().count();
}




int SongEditor::indexOfTrackView(const TrackView *tv)
{
	return static_cast<int>(std::distance(trackViews().begin(), std::ranges::find(trackViews(), tv)));
}




ComboBoxModel *SongEditor::snappingModel() const
{
	return m_snappingModel;
}




SongEditorWindow::SongEditorWindow(Song* song) :
	Editor(Engine::audioEngine()->audioDev()->supportsCapture(), false),
	m_editor(new SongEditor(song)),
	m_crtlAction( nullptr ),
	m_snapSizeLabel( new QLabel( m_toolBar ) )
{
	setWindowTitle( tr( "Song-Editor" ) );
	setWindowIcon( embed::getIconPixmap( "songeditor" ) );

	setCentralWidget(m_editor);
	setAcceptDrops(true);
	m_toolBar->setAcceptDrops(true);
	connect(m_toolBar, SIGNAL(dragEntered(QDragEnterEvent*)), m_editor, SLOT(dragEnterEvent(QDragEnterEvent*)));
	connect(m_toolBar, SIGNAL(dropped(QDropEvent*)), m_editor, SLOT(dropEvent(QDropEvent*)));

	// Set up buttons
	m_playAction->setToolTip(tr("Play song (Space)"));
	m_recordAction->setToolTip(tr("Record samples from Audio-device"));
	m_recordAccompanyAction->setToolTip(tr("Record samples from Audio-device while playing song or pattern track"));
	m_stopAction->setToolTip(tr( "Stop song (Space)" ));

	// Recording-target chooser, inserted just before the stop
	// button: pick which sample track the next recording (mic /
	// audio input) lands on. The menu is rebuilt on show so it
	// always lists the song's current sample tracks.
	if( Engine::audioEngine()->audioDev()->supportsCapture() )
	{
		m_recordTargetButton = new QToolButton( m_toolBar );
		m_recordTargetButton->setObjectName(
			QStringLiteral( "recordTargetButton" ) );
		m_recordTargetButton->setPopupMode( QToolButton::InstantPopup );
		m_recordTargetButton->setToolTip( tr(
			"Track to record audio input (e.g. microphone) on. "
			"Automatic uses an armed clip, else the first sample track." ) );
		m_recordTargetMenu = new QMenu( m_recordTargetButton );
		m_recordTargetButton->setMenu( m_recordTargetMenu );
		connect( m_recordTargetMenu, &QMenu::aboutToShow, this,
			&SongEditorWindow::rebuildRecordTargetMenu );
		updateRecordTargetButton();
		m_toolBar->insertWidget( m_stopAction, m_recordTargetButton );
	}


	// Track actions
	DropToolBar *trackActionsToolBar = addDropToolBarToTop(tr("Track actions"));

	m_addPatternTrackAction = new QAction(embed::getIconPixmap("add_pattern_track"),
									 tr("Add pattern-track"), this);

	m_addSampleTrackAction = new QAction(embed::getIconPixmap("add_sample_track"),
										 tr("Add sample-track"), this);

	m_addAutomationTrackAction = new QAction(embed::getIconPixmap("add_automation"),
											 tr("Add automation-track"), this);

	m_addGroupTrackAction = new QAction(embed::getIconPixmap("folder_opened"),
										 tr("Add group-track"), this);

	connect(m_addPatternTrackAction, SIGNAL(triggered()), m_editor->m_song, SLOT(addPatternTrack()));
	connect(m_addSampleTrackAction, SIGNAL(triggered()), m_editor->m_song, SLOT(addSampleTrack()));
	connect(m_addAutomationTrackAction, SIGNAL(triggered()), m_editor->m_song, SLOT(addAutomationTrack()));
	connect(m_addGroupTrackAction, SIGNAL(triggered()), m_editor->m_song, SLOT(addGroupTrack()));

	trackActionsToolBar->addAction( m_addPatternTrackAction );
	trackActionsToolBar->addAction( m_addSampleTrackAction );
	trackActionsToolBar->addAction( m_addAutomationTrackAction );
	trackActionsToolBar->addAction( m_addGroupTrackAction );

	// "+" button glued underneath the last track (inside the
	// scroll layout, sized to the track-head column like the
	// existing tracks): pick a type, get a new track of that
	// type appended below. Reuses the toolbar actions above;
	// instrument tracks get a plugin submenu (no toolbar button
	// exists for them, and the default preset is rarely wanted).
	auto * addTrackButton = new QPushButton(embed::getIconPixmap("add"),
		tr("Add track"), m_editor->contentWidget()->widget());
	addTrackButton->setObjectName( QStringLiteral( "addTrackButton" ) );
	addTrackButton->setSizePolicy( QSizePolicy::Fixed, QSizePolicy::Fixed );
	addTrackButton->setFixedWidth( m_editor->trackHeadWidth() );

	// Keep the new track in view after adding
	auto scrollToNewTrack = [this]() {
		QTimer::singleShot( 0, this, [this]() {
			auto * vScroll = m_editor->contentWidget()->verticalScrollBar();
			vScroll->setValue( vScroll->maximum() );
		} );
	};

	auto * addTrackMenu = new QMenu( addTrackButton );
	auto * instrumentMenu = addTrackMenu->addMenu(
		embed::getIconPixmap("instrument_track"), tr("Add instrument-track") );
	{
		// Group by provider: bundled LMMS instruments first
		// (alphabetical), then hosted formats. Hosts with
		// subplugins (LV2) are expanded into their individual
		// plugins - loading the bare LV2 host crashes its
		// constructor, which dereferences the subplugin key.
		struct InstrumentEntry
		{
			QString label;
			QString pluginName;
			Plugin::Descriptor::SubPluginFeatures::Key key;
			bool hasKey = false;
			const PixmapLoader * logo = nullptr;
		};

		const auto categoryOf = []( const Plugin::Descriptor * desc ) {
			const QString pluginName = QString::fromUtf8( desc->name ).toLower();
			if( pluginName == QStringLiteral( "lv2instrument" ) )
			{
				return QStringLiteral( "LV2" );
			}
			if( pluginName == QStringLiteral( "vestige" ) )
			{
				return QStringLiteral( "VST" );
			}
			if( pluginName == QStringLiteral( "carla" ) )
			{
				return QStringLiteral( "Carla" );
			}
			return QStringLiteral( "LMMS" );
		};

		QMap<QString, QList<InstrumentEntry>> groups;
		for( const auto * desc : getPluginFactory()->descriptors( Plugin::Type::Instrument ) )
		{
			auto & group = groups[categoryOf( desc )];
			if( desc->subPluginFeatures )
			{
				auto keys = Plugin::Descriptor::SubPluginFeatures::KeyList{};
				desc->subPluginFeatures->listSubPluginKeys( desc, keys );
				for( const auto & key : keys )
				{
					group.append( { key.displayName(),
						QString::fromUtf8( desc->name ), key, true, key.logo() } );
				}
				// No subplugins found: skip the bare host entry
				// entirely (it cannot be loaded without a key).
			}
			else
			{
				group.append( { QString::fromUtf8( desc->displayName ),
					QString::fromUtf8( desc->name ),
					Plugin::Descriptor::SubPluginFeatures::Key{}, false, desc->logo } );
			}
		}

		QStringList groupOrder{ QStringLiteral( "LMMS" ), QStringLiteral( "LV2" ),
			QStringLiteral( "VST" ), QStringLiteral( "Carla" ) };
		for( auto it = groups.begin(); it != groups.end(); ++it )
		{
			if( !groupOrder.contains( it.key() ) )
			{
				groupOrder.append( it.key() );
			}
		}

		for( auto & groupName : groupOrder )
		{
			auto it = groups.find( groupName );
			if( it == groups.end() || it.value().isEmpty() )
			{
				continue;
			}
			auto & entries = it.value();
			std::sort( entries.begin(), entries.end(),
				[]( const InstrumentEntry & a, const InstrumentEntry & b ) {
					return a.label.toLower() < b.label.toLower();
				} );

			if( groups.size() > 1 )
			{
				instrumentMenu->addSection( groupName );
			}
			for( const auto & entry : entries )
			{
				const QPixmap icon = entry.logo ? entry.logo->pixmap() : QPixmap();
				auto * action = instrumentMenu->addAction( icon, entry.label );
				connect( action, &QAction::triggered, this,
					[this, entry]() {
						if( auto * track = dynamic_cast<InstrumentTrack *>(
								Track::create( Track::Type::Instrument, m_editor->m_song ) ) )
						{
							track->loadInstrument( entry.pluginName,
								entry.hasKey ? &entry.key : nullptr );
						}
					} );
				connect( action, &QAction::triggered, this, scrollToNewTrack );
			}
		}
	}
	addTrackMenu->addAction( m_addPatternTrackAction );
	addTrackMenu->addAction( m_addSampleTrackAction );
	addTrackMenu->addAction( m_addAutomationTrackAction );
	addTrackMenu->addAction( m_addGroupTrackAction );
	addTrackButton->setMenu( addTrackMenu );

	m_editor->trackLayout()->addWidget( addTrackButton );
	connect( m_editor, &TrackContainerView::tracksRealigned, this,
		[this, addTrackButton]() {
			m_editor->trackLayout()->removeWidget( addTrackButton );
			m_editor->trackLayout()->addWidget( addTrackButton );
			addTrackButton->setFixedWidth( m_editor->trackHeadWidth() );
		} );
	connect( m_editor, &TrackContainerView::trackHeadWidthChanged, this,
		[addTrackButton]( int width ) { addTrackButton->setFixedWidth( width ); } );

	connect( m_addPatternTrackAction, &QAction::triggered, this, scrollToNewTrack );
	connect( m_addSampleTrackAction, &QAction::triggered, this, scrollToNewTrack );
	connect( m_addAutomationTrackAction, &QAction::triggered, this, scrollToNewTrack );
	connect( m_addGroupTrackAction, &QAction::triggered, this, scrollToNewTrack );


	// Edit actions
	DropToolBar *editActionsToolBar = addDropToolBarToTop(tr("Edit actions"));

	m_editModeGroup = new ActionGroup(this);
	m_drawModeAction = m_editModeGroup->addAction(embed::getIconPixmap("edit_draw"), tr("Draw mode"));
	m_knifeModeAction = m_editModeGroup->addAction(embed::getIconPixmap("edit_knife"), tr("Knife mode (split clips)"));
	m_selectModeAction = m_editModeGroup->addAction(embed::getIconPixmap("edit_select"), tr("Edit mode (select and move)"));
	m_drawModeAction->setChecked(true);

	connect(m_drawModeAction, SIGNAL(triggered()), m_editor, SLOT(setEditModeDraw()));
	connect(m_knifeModeAction, SIGNAL(triggered()), m_editor, SLOT(setEditModeKnife()));
	connect(m_selectModeAction, SIGNAL(triggered()), m_editor, SLOT(setEditModeSelect()));

	editActionsToolBar->addAction( m_drawModeAction );
	editActionsToolBar->addAction( m_knifeModeAction );
	editActionsToolBar->addAction( m_selectModeAction );

	DropToolBar *timeLineToolBar = addDropToolBarToTop(tr("Timeline controls"));
	m_editor->m_timeLine->addToolButtons(timeLineToolBar);

	DropToolBar *insertActionsToolBar = addDropToolBarToTop(tr("Bar insert controls"));
	m_insertBarAction = new QAction(embed::getIconPixmap("insert_bar"), tr("Insert bar"), this);
	m_removeBarAction = new QAction(embed::getIconPixmap("remove_bar"), tr("Remove bar"), this);
	insertActionsToolBar->addAction( m_insertBarAction );
	insertActionsToolBar->addAction( m_removeBarAction );
	connect(m_insertBarAction, SIGNAL(triggered()), song, SLOT(insertBar()));
	connect(m_removeBarAction, SIGNAL(triggered()), song, SLOT(removeBar()));

	DropToolBar *zoomToolBar = addDropToolBarToTop(tr("Zoom controls"));

	auto zoom_lbl = new QLabel(m_toolBar);
	zoom_lbl->setPixmap( embed::getIconPixmap( "zoom" ) );

	// Set slider zoom
	m_zoomingSlider = new AutomatableSlider(m_toolBar, tr("Zoom"));
	m_zoomingSlider->setModel(m_editor->m_zoomingModel);
	m_zoomingSlider->setOrientation(Qt::Horizontal);
	m_zoomingSlider->setPageStep(1);
	m_zoomingSlider->setFocusPolicy(Qt::NoFocus);
	m_zoomingSlider->setFixedSize(100, 26);
	m_zoomingSlider->setToolTip(tr("Zoom"));
	m_zoomingSlider->setContextMenuPolicy(Qt::NoContextMenu);
	connect(m_editor->m_zoomingModel, SIGNAL(dataChanged()), this, SLOT(updateSnapLabel()));

	zoomToolBar->addWidget( zoom_lbl );
	zoomToolBar->addWidget(m_zoomingSlider);

	DropToolBar *snapToolBar = addDropToolBarToTop(tr("Snap controls"));
	auto snap_lbl = new QLabel(m_toolBar);
	snap_lbl->setPixmap( embed::getIconPixmap( "quantize" ) );

	//Set up quantization/snapping selector
	m_snappingComboBox = new ComboBox( m_toolBar );
	m_snappingComboBox->setFixedSize( 80, ComboBox::DEFAULT_HEIGHT );
	m_snappingComboBox->setModel(m_editor->m_snappingModel);
	m_snappingComboBox->setToolTip(tr("Clip snapping size (Free: clips can be placed and stretched anywhere)"));
	connect(m_editor->snappingModel(), SIGNAL(dataChanged()), this, SLOT(updateSnapLabel()));

	m_setProportionalSnapAction = new QAction(embed::getIconPixmap("proportional_snap"),
											 tr("Toggle proportional snap on/off"), this);
	m_setProportionalSnapAction->setCheckable(true);
	m_setProportionalSnapAction->setChecked(false);
	connect(m_setProportionalSnapAction, SIGNAL(triggered()), m_editor, SLOT(toggleProportionalSnap()));
	connect(m_setProportionalSnapAction, SIGNAL(triggered()), this, SLOT(updateSnapLabel()));

	snapToolBar->addWidget( snap_lbl );
	snapToolBar->addWidget( m_snappingComboBox );
	snapToolBar->addSeparator();
	snapToolBar->addAction( m_setProportionalSnapAction );

	snapToolBar->addSeparator();
	snapToolBar->addWidget( m_snapSizeLabel );

	connect(song, SIGNAL(projectLoaded()), this, SLOT(adjustUiAfterProjectLoad()));
	connect(this, SIGNAL(resized()), m_editor, SLOT(updatePositionLine()));
}

QSize SongEditorWindow::sizeHint() const
{
	return {900, 300};
}

void SongEditorWindow::updateSnapLabel(){
	if (m_setProportionalSnapAction->isChecked())
	{
		m_snapSizeLabel->setText(QString("Snap: ") + m_editor->getSnapSizeString());
		m_snappingComboBox->setToolTip(tr("Base snapping size"));
	}
	else
	{
		m_snappingComboBox->setToolTip(tr("Clip snapping size (Free: clips can be placed and stretched anywhere)"));
		m_snapSizeLabel->clear();
	}
}




void SongEditorWindow::syncEditMode(){
	m_editModeGroup->checkedAction()->trigger();
}




void SongEditorWindow::resizeEvent(QResizeEvent *event)
{
	// Needed so QMainWindow lays out the central widget/toolbars;
	// without it the editor content does not fill the window on
	// first show (e.g. maximized in the tabbed workspace).
	QMainWindow::resizeEvent(event);

	emit resized();
}


void SongEditorWindow::changeEvent(QEvent *event)
{
	QWidget::changeEvent(event);
	if (event->type() == QEvent::WindowStateChange)
	{
		m_editor->realignTracks();
	}
}


void SongEditorWindow::play()
{
	emit playTriggered();
	if( Engine::getSong()->playMode() != Song::PlayMode::Song )
	{
		Engine::getSong()->playSong();
	}
	else
	{
		Engine::getSong()->togglePause();
	}
}


void SongEditorWindow::updateRecordTargetButton()
{
	if( !m_recordTargetButton )
	{
		return;
	}

	// Drop a target that no longer belongs to the song (deleted
	// track, or a leftover from a previous project).
	bool valid = false;
	if( m_recordTargetTrack )
	{
		for( auto * track : m_editor->m_song->tracks() )
		{
			if( track == m_recordTargetTrack )
			{
				valid = true;
				break;
			}
		}
	}
	if( m_recordTargetTrack && !valid )
	{
		m_recordTargetTrack = nullptr;
	}

	if( valid )
	{
		const QString name = m_recordTargetTrack->name().isEmpty()
			? tr( "Sample track" ) : m_recordTargetTrack->name();
		m_recordTargetButton->setText( tr( "Rec: %1" ).arg( name ) );
	}
	else
	{
		m_recordTargetButton->setText( tr( "Rec: Auto" ) );
	}
}



void SongEditorWindow::setRecordTarget( SampleTrack * track )
{
	m_recordTargetTrack = track;
	if( track )
	{
		// Keep the button label following renames, and refresh
		// when the track goes away.
		connect( track, SIGNAL( dataChanged() ), this,
			SLOT( updateRecordTargetButton() ), Qt::UniqueConnection );
		connect( track, &QObject::destroyed, this,
			&SongEditorWindow::updateRecordTargetButton,
			Qt::UniqueConnection );
	}
	updateRecordTargetButton();
}



void SongEditorWindow::rebuildRecordTargetMenu()
{
	if( !m_recordTargetMenu )
	{
		return;
	}
	m_recordTargetMenu->clear();

	auto * song = m_editor->m_song;
	std::vector<SampleTrack *> sampleTracks;
	for( auto * track : song->tracks() )
	{
		if( auto * sampleTrack = dynamic_cast<SampleTrack *>( track ) )
		{
			sampleTracks.push_back( sampleTrack );
		}
	}

	auto * autoAction = m_recordTargetMenu->addAction(
		tr( "Automatic (armed clip / first sample track)" ) );
	autoAction->setCheckable( true );
	autoAction->setChecked( !m_recordTargetTrack );
	connect( autoAction, &QAction::triggered, this,
		[this]() { setRecordTarget( nullptr ); } );

	if( !sampleTracks.empty() )
	{
		m_recordTargetMenu->addSeparator();
	}
	for( auto * sampleTrack : sampleTracks )
	{
		const QString label = sampleTrack->name().isEmpty()
			? tr( "Sample track" ) : sampleTrack->name();
		auto * action = m_recordTargetMenu->addAction( label );
		action->setCheckable( true );
		action->setChecked( m_recordTargetTrack == sampleTrack );
		const QPointer<SampleTrack> target = sampleTrack;
		connect( action, &QAction::triggered, this,
			[this, target]() {
				if( target )
				{
					setRecordTarget( target.data() );
				}
			} );
	}

	m_recordTargetMenu->addSeparator();
	auto * newAction = m_recordTargetMenu->addAction(
		embed::getIconPixmap( "add_sample_track" ),
		tr( "New sample track" ) );
	connect( newAction, &QAction::triggered, this,
		[this, sampleTracks]() {
			m_addSampleTrackAction->trigger();
			for( auto * track : m_editor->m_song->tracks() )
			{
				auto * sampleTrack =
					dynamic_cast<SampleTrack *>( track );
				if( sampleTrack
					&& std::find( sampleTracks.begin(),
							sampleTracks.end(), sampleTrack )
						== sampleTracks.end() )
				{
					setRecordTarget( sampleTrack );
					break;
				}
			}
		} );
}



void SongEditorWindow::ensureRecordClip()
{
	auto * song = m_editor->m_song;

	const auto collectSampleTracks = [song]() {
		std::vector<SampleTrack *> result;
		for( auto * track : song->tracks() )
		{
			if( auto * sampleTrack =
					dynamic_cast<SampleTrack *>( track ) )
			{
				result.push_back( sampleTrack );
			}
		}
		return result;
	};
	const std::vector<SampleTrack *> sampleTracks = collectSampleTracks();

	auto armedClipOn = []( SampleTrack * track ) -> SampleClip * {
		for( auto * clip : track->getClips() )
		{
			if( auto * sampleClip =
					dynamic_cast<SampleClip *>( clip ) )
			{
				if( sampleClip->isRecord() )
				{
					return sampleClip;
				}
			}
		}
		return nullptr;
	};

	// Arm @p clip for capture, fixing the states that silently
	// swallow recordings: a muted clip never spawns a record
	// handle (SampleTrack::play gates on it), and a zero-length
	// clip never plays.
	const auto armClip = []( SampleClip * clip ) {
		clip->setMuted( false );
		if( static_cast<int>( clip->length() ) == 0 )
		{
			clip->changeLength( TimePos( 16, 0 ) );
		}
	};

	// Validate the explicitly chosen target (if any).
	SampleTrack * target = nullptr;
	if( m_recordTargetTrack )
	{
		for( auto * sampleTrack : sampleTracks )
		{
			if( sampleTrack == m_recordTargetTrack )
			{
				target = sampleTrack;
				break;
			}
		}
		if( !target )
		{
			m_recordTargetTrack = nullptr;
			updateRecordTargetButton();
		}
	}

	if( target )
	{
		// Explicit choice wins: disarm clips on every other
		// sample track so only the chosen track captures (two
		// armed clips would otherwise record the same input
		// into both), and keep just the first armed clip on
		// the target itself.
		for( auto * sampleTrack : sampleTracks )
		{
			if( sampleTrack == target )
			{
				continue;
			}
			for( auto * clip : sampleTrack->getClips() )
			{
				if( auto * sampleClip =
						dynamic_cast<SampleClip *>( clip ) )
				{
					if( sampleClip->isRecord() )
					{
						sampleClip->setRecord( false );
					}
				}
			}
		}

		bool keptArmed = false;
		for( auto * clip : target->getClips() )
		{
			auto * sampleClip = dynamic_cast<SampleClip *>( clip );
			if( sampleClip && sampleClip->isRecord() )
			{
				if( keptArmed )
				{
					sampleClip->setRecord( false );
				}
				else
				{
					keptArmed = true;
					armClip( sampleClip );
				}
			}
		}
		if( keptArmed )
		{
			return;
		}
	}
	else
	{
		// Respect an already armed clip (right-click a sample
		// clip in the timeline and choose Record to arm one
		// manually)
		for( auto * sampleTrack : sampleTracks )
		{
			if( auto * armed = armedClipOn( sampleTrack ) )
			{
				armClip( armed );
				return;
			}
		}

		target = sampleTracks.empty() ? nullptr : sampleTracks.front();
		if( !target )
		{
			// Private slot upstream; go through the toolbar action
			m_addSampleTrackAction->trigger();
			const auto created = collectSampleTracks();
			target = created.empty() ? nullptr : created.front();
		}
		if( !target )
		{
			return;
		}
	}

	// New clip at the start of the current bar; playback (and
	// therefore recording) starts from the playhead, and the
	// clip can be dragged anywhere in the timeline afterwards.
	// Clips start with length 0 (invisible and never played), so
	// give it an initial 16 bars: playback then keeps running
	// (and capturing) well past a few bars, instead of the song
	// ending at a short clip boundary mid-take. Recording
	// extends the clip on stop if the take runs longer.
	const TimePos pos( m_editor->currentPosition().getBar(), 0 );
	if( auto * clip = dynamic_cast<SampleClip *>( target->createClip( pos ) ) )
	{
		clip->setRecord( true );
		clip->setMuted( false );
		clip->changeLength( TimePos( 16, 0 ) );
	}
}



void SongEditorWindow::startRecording()
{
	record();
}



bool SongEditorWindow::selectRecordTrackByName( const QString & name )
{
	for( auto * track : m_editor->m_song->tracks() )
	{
		auto * sampleTrack = dynamic_cast<SampleTrack *>( track );
		if( sampleTrack && sampleTrack->name() == name )
		{
			setRecordTarget( sampleTrack );
			return true;
		}
	}
	return false;
}



void SongEditorWindow::record()
{
	ensureRecordClip();
	// Recording only captures while the song plays (handles are
	// spawned by SampleTrack during playback), so start playback
	// in recording mode right away.
	m_editor->m_song->playAndRecord();
	m_editor->m_timeLine->setRecording(true);
	m_editor->m_positionLine->setRecording(true);
}




void SongEditorWindow::recordAccompany()
{
	ensureRecordClip();
	m_editor->m_song->playAndRecord();
	m_editor->m_timeLine->setRecording(true);
	m_editor->m_positionLine->setRecording(true);
}




void SongEditorWindow::stop()
{
	m_editor->m_song->stop();
	getGUI()->pianoRoll()->stopRecording();
	m_editor->m_timeLine->setRecording(false);
	m_editor->m_positionLine->setRecording(false);
}




void SongEditorWindow::lostFocus()
{
	if( m_crtlAction )
	{
		m_crtlAction->setChecked( true );
		m_crtlAction->trigger();
	}
}




void SongEditorWindow::adjustUiAfterProjectLoad()
{
	// A target chosen in the previous project does not carry over
	setRecordTarget( nullptr );

	// make sure to bring us to front as the song editor is the central
	// widget in a song and when just opening a song in order to listen to
	// it, it's very annoying to manually bring up the song editor each time
	getGUI()->mainWindow()->workspace()->setActiveSubWindow(
			qobject_cast<QMdiSubWindow *>( parentWidget() ) );
	connect( qobject_cast<SubWindow *>( parentWidget() ), SIGNAL(focusLost()), this, SLOT(lostFocus()));
	m_editor->scrolled(0);
}


} // namespace lmms::gui


