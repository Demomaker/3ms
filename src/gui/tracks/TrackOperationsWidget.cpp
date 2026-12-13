/*
 * TrackOperationsWidget.cpp - implementation of TrackOperationsWidget class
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

#include "TrackOperationsWidget.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>

#include "AutomatableButton.h"
#include "AutomationClip.h"
#include "AutomationTrackView.h"
#include "ColorChooser.h"
#include "ConfigManager.h"
#include "embed.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrackView.h"
#include "MainWindow.h"
#include "lmms_math.h"
#include "KeyboardShortcuts.h"
#include "RenderManager.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackContainer.h"
#include "TrackContainerView.h"
#include "TrackGrip.h"
#include "TrackView.h"

namespace lmms::gui
{

TrackOperationsWidget::TrackOperationsWidget(TrackView* parent)
	: QWidget(parent)
	, m_trackView(parent)
{
	setToolTip(tr("Press <%1> while clicking on move-grip "
				"to begin a new drag'n'drop action." ).arg(UI_CTRL_KEY) );

	auto toMenu = new QMenu(this);
	connect( toMenu, SIGNAL(aboutToShow()), this, SLOT(updateMenu()));


	setObjectName( "automationEnabled" );

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->setAlignment(Qt::AlignTop);

	m_trackGrip = new TrackGrip(m_trackView, this);
	layout->addWidget(m_trackGrip);

	// This widget holds the gear icon and the mute and solo
	// buttons in a layout.
	auto operationsWidget = new QWidget(this);
	auto operationsLayout = new QHBoxLayout(operationsWidget);
	operationsLayout->setContentsMargins(2, 6, 0, 6);
	operationsLayout->setSpacing(2);

	m_trackOps = new QPushButton(operationsWidget);
	m_trackOps->setFocusPolicy( Qt::NoFocus );
	m_trackOps->setMenu( toMenu );
	m_trackOps->setToolTip(tr("Actions"));
	m_trackOps->setCursor(Qt::PointingHandCursor);

	m_muteBtn = new AutomatableButton(operationsWidget, tr("Mute"));
	m_muteBtn->setCheckable(true);
	m_muteBtn->setToolTip(tr("Mute"));
	m_muteBtn->setObjectName("btn-mute");
	m_soloBtn = new AutomatableButton(operationsWidget, tr("Solo"));
	m_soloBtn->setCheckable(true);
	m_soloBtn->setToolTip(tr("Solo"));
	m_soloBtn->setObjectName("btn-solo");

	operationsLayout->addWidget(m_trackOps);
	operationsLayout->addWidget(m_muteBtn);
	operationsLayout->addWidget(m_soloBtn);

	layout->addWidget(operationsWidget, 0, Qt::AlignTop | Qt::AlignLeading);

	connect( this, SIGNAL(trackRemovalScheduled(lmms::gui::TrackView*)),
			m_trackView->trackContainerView(),
				SLOT(deleteTrackView(lmms::gui::TrackView*)),
							Qt::QueuedConnection );

	connect( m_trackView->getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(update()));

	connect(m_trackView->getTrack(), SIGNAL(colorChanged()), this, SLOT(update()));
}


void TrackOperationsWidget::paintEvent(QPaintEvent*)
{
	QPainter p( this );

	p.fillRect(rect(), palette().brush(QPalette::Window));
}


bool TrackOperationsWidget::confirmRemoval()
{
	bool needConfirm = ConfigManager::inst()->value("ui", "trackdeletionwarning", "1").toInt();
	if (!needConfirm){ return true; }
	
	QString messageRemoveTrack = tr("After removing a track, it can not "
					"be recovered. Are you sure you want to remove track \"%1\"?")
					.arg(m_trackView->getTrack()->name());
	QString messageTitleRemoveTrack = tr("Confirm removal");
	QString askAgainText = tr("Don't ask again");
	auto askAgainCheckBox = new QCheckBox(askAgainText, nullptr);
	auto onCheckedStateChanged = [](auto state){
		// Invert button state, if it's checked we *shouldn't* ask again
		ConfigManager::inst()->setValue("ui", "trackdeletionwarning", state != Qt::Unchecked ? "0" : "1");
	};

#if (QT_VERSION >= QT_VERSION_CHECK(6, 7, 0))
	connect(askAgainCheckBox, &QCheckBox::checkStateChanged, onCheckedStateChanged);
#else
	connect(askAgainCheckBox, &QCheckBox::stateChanged, onCheckedStateChanged);
#endif

	QMessageBox mb;
	mb.setText(messageRemoveTrack);
	mb.setWindowTitle(messageTitleRemoveTrack);
	mb.setIcon(QMessageBox::Warning);
	mb.addButton(QMessageBox::Cancel);
	mb.addButton(QMessageBox::Ok);
	mb.setCheckBox(askAgainCheckBox);
	mb.setDefaultButton(QMessageBox::Cancel);

	return mb.exec() == QMessageBox::Ok;
}


void TrackOperationsWidget::cloneTrack()
{
	TrackContainerView *tcView = m_trackView->trackContainerView();

	Track *newTrack = m_trackView->getTrack()->clone();
	TrackView *newTrackView = tcView->createTrackView( newTrack );

	int index = tcView->trackViews().indexOf( m_trackView );
	int i = tcView->trackViews().size();
	while ( i != index + 1 )
	{
		tcView->moveTrackView( newTrackView, i - 1 );
		i--;
	}

	if (m_soloBtn->model()->value())
	{
		// if this track was solo, make the new track the new solo
		newTrack->toggleSolo();
	}
}


void TrackOperationsWidget::clearTrack()
{
	Track * t = m_trackView->getTrack();
	t->addJournalCheckPoint();
	t->lock();
	t->deleteClips();
	t->unlock();
}


void TrackOperationsWidget::removeTrack()
{
	if (confirmRemoval())
	{
		emit trackRemovalScheduled(m_trackView);
	}
}

void TrackOperationsWidget::selectTrackColor()
{
	const auto newColor = ColorChooser{this}
		.withPalette(ColorChooser::Palette::Track)
		->getColor(m_trackView->getTrack()->color().value_or(Qt::white));

	if (!newColor.isValid()) { return; }

	const auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(newColor);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::resetTrackColor()
{
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(std::nullopt);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::randomizeTrackColor()
{
	QColor buffer = ColorChooser::getPalette(ColorChooser::Palette::Track)[fastRand(48)];
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(buffer);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::resetClipColors()
{
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	for (auto clip : track->getClips())
	{
		clip->setColor(std::nullopt);
	}
	Engine::getSong()->setModified();
}


namespace
{

// Nearest group header above the given track in container order
Track* groupHeaderAbove(Track* track)
{
	if (!track || !track->trackContainer())
	{
		return nullptr;
	}
	Track* found = nullptr;
	for (auto* t : track->trackContainer()->tracks())
	{
		if (t == track)
		{
			break;
		}
		if (t->isGroup())
		{
			found = t;
		}
	}
	return found;
}

} // anonymous namespace



void TrackOperationsWidget::updateMenu()
{
	QMenu * toMenu = m_trackOps->menu();
	toMenu->clear();
	toMenu->addAction( embed::getIconPixmap( "edit_copy", 16, 16 ),
						tr( "Clone this track" ),
						this, SLOT(cloneTrack()));
	toMenu->addAction( embed::getIconPixmap( "cancel", 16, 16 ),
						tr( "Remove this track" ),
						this, SLOT(removeTrack()));

	if( ! m_trackView->trackContainerView()->fixedClips() )
	{
		toMenu->addAction( tr( "Clear this track" ), this, SLOT(clearTrack()));
	}
	if (QMenu *mixerMenu = m_trackView->createMixerMenu(tr("Channel %1: %2"), tr("Assign to new Mixer Channel")))
	{
		toMenu->addMenu(mixerMenu);
	}

	if (auto trackView = dynamic_cast<InstrumentTrackView*>(m_trackView))
	{
		toMenu->addSeparator();
		toMenu->addMenu(trackView->midiMenu());
	}

	// Freeze is song-editor only: in the beat/bassline editor the track
	// plays patterns rather than a timeline, so a song-length render
	// would not line up with the pattern clips.
	if (dynamic_cast<InstrumentTrackView*>(m_trackView)
		&& m_trackView->trackContainerView()->model() == Engine::getSong())
	{
		toMenu->addAction(tr("Freeze to audio track"), this, SLOT(freezeTrack()));
	}
	if( dynamic_cast<AutomationTrackView *>( m_trackView ) )
	{
		toMenu->addAction( tr( "Turn all recording on" ), this, SLOT(recordingOn()));
		toMenu->addAction( tr( "Turn all recording off" ), this, SLOT(recordingOff()));
	}

	// Group (folder track) actions, Song-Editor only
	if (auto* track = m_trackView->getTrack())
	{
		if (track->isGroup())
		{
			toMenu->addSeparator();
			toMenu->addAction(track->groupCollapsed() ? tr("Expand group") : tr("Collapse group"),
								this, SLOT(toggleGroupCollapsed()));
			auto* ungroupAll = toMenu->addAction(tr("Ungroup all tracks"),
								this, SLOT(ungroupAllTracks()));
			ungroupAll->setEnabled(!track->groupChildren().empty());
		}
		else if (m_trackView->trackContainerView()->model() == Engine::getSong())
		{
			toMenu->addSeparator();
			if (track->groupParent())
			{
				toMenu->addAction(tr("Remove from group"), this, SLOT(removeFromGroup()));
			}
			else
			{
				auto* addAbove = toMenu->addAction(tr("Add to group above"),
								this, SLOT(addToGroupAbove()));
				addAbove->setEnabled(groupHeaderAbove(track) != nullptr);
			}
		}
	}

	toMenu->addSeparator();

	QMenu* colorMenu = toMenu->addMenu(tr("Track color"));
	colorMenu->setIcon(embed::getIconPixmap("colorize"));
	colorMenu->addAction(tr("Change"), this, SLOT(selectTrackColor()));
	colorMenu->addAction(tr("Reset"), this, SLOT(resetTrackColor()));
	colorMenu->addAction(tr("Pick random"), this, SLOT(randomizeTrackColor()));
	colorMenu->addSeparator();
	colorMenu->addAction(tr("Reset clip colors"), this, SLOT(resetClipColors()));
}


void TrackOperationsWidget::toggleGroupCollapsed()
{
	auto* track = m_trackView->getTrack();
	if (!track || !track->isGroup())
	{
		return;
	}
	track->addJournalCheckPoint();
	track->setGroupCollapsed(!track->groupCollapsed());
	m_trackView->trackContainerView()->applyGroupVisibility();
	m_trackView->update();
	if (auto song = Engine::getSong())
	{
		song->setModified();
	}
}



void TrackOperationsWidget::ungroupAllTracks()
{
	auto* track = m_trackView->getTrack();
	if (!track || !track->isGroup())
	{
		return;
	}
	for (auto* child : track->groupChildren())
	{
		child->addJournalCheckPoint();
		child->setGroupParent(nullptr);
	}
	m_trackView->trackContainerView()->applyGroupVisibility();
	if (auto song = Engine::getSong())
	{
		song->setModified();
	}
}



void TrackOperationsWidget::addToGroupAbove()
{
	auto* track = m_trackView->getTrack();
	if (!track || track->groupParent())
	{
		return;
	}
	if (auto* header = groupHeaderAbove(track))
	{
		track->addJournalCheckPoint();
		track->setGroupParent(header);
		m_trackView->trackContainerView()->applyGroupVisibility();
		if (auto song = Engine::getSong())
		{
			song->setModified();
		}
	}
}



void TrackOperationsWidget::removeFromGroup()
{
	auto* track = m_trackView->getTrack();
	if (!track || !track->groupParent())
	{
		return;
	}
	track->addJournalCheckPoint();
	track->setGroupParent(nullptr);
	m_trackView->trackContainerView()->applyGroupVisibility();
	if (auto song = Engine::getSong())
	{
		song->setModified();
	}
}



void TrackOperationsWidget::toggleRecording( bool on )
{
	auto atv = dynamic_cast<AutomationTrackView*>(m_trackView);
	if( atv )
	{
		for( Clip * clip : atv->getTrack()->getClips() )
		{
			auto ap = dynamic_cast<AutomationClip*>(clip);
			if( ap ) { ap->setRecording( on ); }
		}
		atv->update();
	}
}


void TrackOperationsWidget::recordingOn()
{
	toggleRecording( true );
}


void TrackOperationsWidget::recordingOff()
{
	toggleRecording( false );
}




void TrackOperationsWidget::freezeTrack()
{
	auto * track = m_trackView->getTrack();
	if( !track || m_freezeRenderer
		|| track->type() != Track::Type::Instrument )
	{
		return;
	}

	// Render only this track: mute every other audible song track and
	// remember their states. Automation tracks are left untouched so
	// automation is baked into the frozen audio.
	m_freezeSavedMutes.clear();
	for( auto * t : Engine::getSong()->tracks() )
	{
		m_freezeSavedMutes[t] = t->isMuted();
		if( t->type() == Track::Type::Instrument
			|| t->type() == Track::Type::Sample
			|| t->type() == Track::Type::Pattern )
		{
			t->setMuted( t != track );
		}
	}
	track->setMuted( false );
	m_freezeSourceTrack = track;

	const QString frozenDir =
		QDir( ConfigManager::inst()->workingDir() ).filePath( "frozen" );
	QDir().mkpath( frozenDir );

	QString baseName = track->name();
	baseName.replace( QRegularExpression( "[^A-Za-z0-9_-]+" ), "_" );
	if( baseName.isEmpty() )
	{
		baseName = "track";
	}
	const QString stamp =
		QDateTime::currentDateTime().toString( "yyyyMMdd-HHmmss" );
	m_freezePath = QDir( frozenDir ).filePath(
		QString( "%1-frozen-%2.wav" ).arg( baseName, stamp ) );

	Engine::getSong()->setExportLoop( false );
	const auto sampleRate =
		static_cast<sample_rate_t>( Engine::audioEngine()->outputSampleRate() );
	m_freezeRenderer = new RenderManager(
		OutputSettings{sampleRate, 160,
			OutputSettings::BitDepth::Depth16Bit,
			OutputSettings::StereoMode::JointStereo},
		ProjectRenderer::ExportFileFormat::Wave, m_freezePath );

	m_freezeProgress = new QProgressDialog(
		tr( "Freezing track \"%1\"..." ).arg( track->name() ),
		tr( "Cancel" ), 0, 100, gui::getGUI()->mainWindow() );
	m_freezeProgress->setWindowModality( Qt::WindowModal );
	m_freezeProgress->setMinimumDuration( 0 );
	m_freezeProgress->show();

	connect( m_freezeProgress, &QProgressDialog::canceled, this, [this]() {
		if( m_freezeRenderer )
		{
			m_freezeRenderer->abortProcessing();
		}
		finishFreeze( false );
	} );
	connect( m_freezeRenderer, &RenderManager::progressChanged,
		m_freezeProgress, &QProgressDialog::setValue );
	connect( m_freezeRenderer, &RenderManager::finished, this, [this]() {
		finishFreeze( true );
	} );

	m_freezeRenderer->renderProject();
}




void TrackOperationsWidget::finishFreeze( bool success )
{
	if( !m_freezeRenderer )
	{
		return; // already cleaned up (e.g. cancel followed by finished)
	}

	auto * renderer = m_freezeRenderer;
	m_freezeRenderer = nullptr;
	auto * sourceTrack = m_freezeSourceTrack;
	m_freezeSourceTrack = nullptr;
	const QString frozenPath = m_freezePath;
	m_freezePath.clear();

	for( auto it = m_freezeSavedMutes.begin();
		it != m_freezeSavedMutes.end(); ++it )
	{
		it.key()->setMuted( it.value() );
	}
	m_freezeSavedMutes.clear();

	// Deleting the renderer restores the live audio device.
	delete renderer;

	if( m_freezeProgress )
	{
		m_freezeProgress->close();
		m_freezeProgress->deleteLater();
		m_freezeProgress = nullptr;
	}

	if( !success || !sourceTrack || !QFileInfo::exists( frozenPath ) )
	{
		if( success )
		{
			qWarning() << "Freeze failed: rendered file missing:" << frozenPath;
		}
		return;
	}

	// The frozen WAV spans the whole song, so a clip at position 0
	// lines up with the original track regardless of its clip layout.
	auto * frozenTrack = dynamic_cast<SampleTrack *>(
		Track::create( Track::Type::Sample, Engine::getSong() ) );
	if( !frozenTrack )
	{
		return;
	}
	frozenTrack->setName( sourceTrack->name() + tr( " (frozen)" ) );

	auto * clip = dynamic_cast<SampleClip *>(
		frozenTrack->createClip( TimePos( 0 ) ) );
	if( clip )
	{
		clip->setSampleFile( frozenPath );
	}

	// The original track stays in the project, muted. Unmute it and
	// delete the frozen track to undo a freeze.
	sourceTrack->setMuted( true );
	Engine::getSong()->updateLength();
	Engine::getSong()->setModified();

	qInfo() << "Froze track" << sourceTrack->name() << "to" << frozenPath;
}


} // namespace lmms::gui
