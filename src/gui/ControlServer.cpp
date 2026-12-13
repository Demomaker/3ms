/*
 * ControlServer.cpp - local socket control interface for automation/agents
 *
 * Copyright (c) 2026 3MS Developers
 *
 * This file is part of 3MS.
 *
 * 3MS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * 3MS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "ControlServer.h"
#include "Mixer.h"
#include "TempoSyncKnobModel.h"
#include "ProjectJournal.h"
#include "ModelVisitor.h"
#include "Instrument.h"
#include "EffectChain.h"
#include "Effect.h"
#include "ComboBoxModel.h"
#include "AutomationTrack.h"
#include "Note.h"
#include "InstrumentTrack.h"

#include <unistd.h>

#include <cmath>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMouseEvent>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QTabBar>
#include <QTimer>
#include <QTreeWidget>
#include <QToolTip>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "LoudnessMeter.h"
#include "MainWindow.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "MidiClip.h"
#include "OutputSettings.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectRenderer.h"
#include "RenderManager.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"

namespace lmms::gui
{

namespace
{

QJsonValue jsonNumber( double v )
{
	return std::isfinite( v ) ? QJsonValue( v ) : QJsonValue( QJsonValue::Null );
}

QJsonObject okResult( QJsonObject result )
{
	QJsonObject reply;
	reply["ok"] = true;
	reply["result"] = result;
	return reply;
}

QJsonObject errorResult( const QString & message )
{
	QJsonObject reply;
	reply["ok"] = false;
	reply["error"] = message;
	return reply;
}

QString trackTypeName( Track::Type type )
{
	switch( type )
	{
	case Track::Type::Instrument: return QStringLiteral( "instrument" );
	case Track::Type::Pattern: return QStringLiteral( "pattern" );
	case Track::Type::Sample: return QStringLiteral( "sample" );
	case Track::Type::Automation: return QStringLiteral( "automation" );
	case Track::Type::HiddenAutomation: return QStringLiteral( "hidden-automation" );
	case Track::Type::Group: return QStringLiteral( "group" );
	case Track::Type::Event: return QStringLiteral( "event" );
	case Track::Type::Video: return QStringLiteral( "video" );
	default: return QStringLiteral( "unknown" );
	}
}

} // namespace



ControlServer::ControlServer( const QString & socketPath, QObject * parent ) :
	QObject( parent ),
	m_server( new QLocalServer( this ) ),
	m_socketPath( socketPath )
{
	connect( m_server, &QLocalServer::newConnection, this,
		&ControlServer::onNewConnection );
}



ControlServer::~ControlServer()
{
	delete m_renderer;
	QLocalServer::removeServer( m_socketPath );
}



bool ControlServer::start()
{
	QLocalServer::removeServer( m_socketPath );
	if( !m_server->listen( m_socketPath ) )
	{
		qWarning() << "3MS control socket failed to listen on"
			<< m_socketPath << ":" << m_server->errorString();
		return false;
	}
	qInfo() << "3MS control socket listening on" << m_socketPath;
	return true;
}



void ControlServer::onNewConnection()
{
	while( auto * socket = m_server->nextPendingConnection() )
	{
		m_buffers[socket] = QByteArray();
		connect( socket, &QLocalSocket::readyRead, this,
			&ControlServer::onReadyRead );
		connect( socket, &QLocalSocket::disconnected, this,
			&ControlServer::onDisconnected );
	}
}



void ControlServer::onDisconnected()
{
	auto * socket = qobject_cast<QLocalSocket *>( sender() );
	m_buffers.remove( socket );
	socket->deleteLater();
}



void ControlServer::onReadyRead()
{
	auto * socket = qobject_cast<QLocalSocket *>( sender() );
	if( !socket )
	{
		return;
	}
	m_buffers[socket] += socket->readAll();

	while( true )
	{
		const int nl = m_buffers[socket].indexOf( '\n' );
		if( nl < 0 )
		{
			break;
		}
		const QByteArray line = m_buffers[socket].left( nl ).trimmed();
		m_buffers[socket].remove( 0, nl + 1 );
		if( line.isEmpty() )
		{
			continue;
		}

		bool quitAfterReply = false;
		QJsonObject reply;
		const QJsonParseError parseError;
		const QJsonDocument doc = QJsonDocument::fromJson( line );
		if( doc.isNull() || !doc.isObject() )
		{
			reply = errorResult( QStringLiteral( "invalid JSON object" ) );
		}
		else
		{
			reply = handleCommand( doc.object(), quitAfterReply );
		}
		socket->write( QJsonDocument( reply ).toJson( QJsonDocument::Compact )
			+ '\n' );
		socket->flush();
		if( quitAfterReply )
		{
			// Graceful quit first; a modified project would
			// otherwise block forever on the modal save prompt
			// (invisible headless). Fall back to a hard exit so
			// automation harnesses never hang on shutdown.
			QTimer::singleShot( 0, qApp, &QCoreApplication::quit );
			QTimer::singleShot( 3000, qApp, []() { ::_exit( 0 ); } );
			return;
		}
	}
}



QJsonObject ControlServer::handleCommand( const QJsonObject & request,
	bool & quitAfterReply )
{
	quitAfterReply = false;
	const QString cmd = request.value( "cmd" ).toString();

	if( cmd == QStringLiteral( "ping" ) )
	{
		QJsonObject result;
		result["version"] = qApp->applicationVersion();
		result["socket"] = m_socketPath;
		result["time"] = QDateTime::currentDateTimeUtc().toString( Qt::ISODate );
		return okResult( result );
	}
	if( cmd == QStringLiteral( "status" ) )
	{
		return okResult( cmdStatus() );
	}
	if( cmd == QStringLiteral( "screenshot" ) )
	{
		return cmdScreenshot( request );
	}
	if( cmd == QStringLiteral( "ui_tree" ) )
	{
		return okResult( cmdUiTree( request ) );
	}
	if( cmd == QStringLiteral( "project_info" ) )
	{
		return okResult( cmdProjectInfo() );
	}
	if( cmd == QStringLiteral( "play" ) )
	{
		auto * song = Engine::getSong();
		if( song->playMode() != Song::PlayMode::Song )
		{
			song->playSong();
		}
		else
		{
			song->togglePause();
		}
		return okResult( cmdStatus() );
	}
	if( cmd == QStringLiteral( "stop" ) )
	{
		Engine::getSong()->stop();
		return okResult( cmdStatus() );
	}
	if( cmd == QStringLiteral( "record" ) )
	{
		auto * se = getGUI() ? getGUI()->songEditor() : nullptr;
		if( !se )
		{
			return errorResult( QStringLiteral( "song editor unavailable" ) );
		}
		const QString track = request.value( "track" ).toString();
		if( !track.isEmpty() && !se->selectRecordTrackByName( track ) )
		{
			return errorResult(
				QStringLiteral( "no sample track named '%1'" ).arg( track ) );
		}
		se->startRecording();
		return okResult( cmdStatus() );
	}
	if( cmd == QStringLiteral( "render" ) )
	{
		return cmdRender( request );
	}
	if( cmd == QStringLiteral( "render_status" ) )
	{
		return okResult( cmdRenderStatus() );
	}
	if( cmd == QStringLiteral( "config_get" ) )
	{
		return cmdConfigGet( request );
	}
	if( cmd == QStringLiteral( "config_set" ) )
	{
		return cmdConfigSet( request );
	}
	if( cmd == QStringLiteral( "open_project" ) )
	{
		const QString path = request.value( "path" ).toString();
		if( path.isEmpty() || !QFileInfo::exists( path ) )
		{
			return errorResult( QStringLiteral( "project file not found: %1" ).arg( path ) );
		}
		Engine::getSong()->loadProject( path );
		return okResult( cmdProjectInfo() );
	}
	if( cmd == QStringLiteral( "activate_window" ) )
	{
		return cmdActivateWindow( request );
	}
	if( cmd == QStringLiteral( "open_piano_roll" ) )
	{
		return cmdOpenPianoRoll( request );
	}
	if( cmd == QStringLiteral( "open_automation" ) )
	{
		return cmdOpenAutomation( request );
	}
	if( cmd == QStringLiteral( "open_settings" ) )
	{
		return cmdOpenSettings();
	}
	if( cmd == QStringLiteral( "click_button" ) )
	{
		return cmdClickButton( request );
	}
	if( cmd == QStringLiteral( "activate_action" ) )
	{
		return cmdActivateAction( request );
	}
	if( cmd == QStringLiteral( "click_tree_item" ) )
	{
		return cmdClickTreeItem( request );
	}
	if( cmd == QStringLiteral( "click_at" ) )
	{
		return cmdClickAt( request );
	}
	if( cmd == QStringLiteral( "resize" ) )
	{
		auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;
		const int w = request.value( QStringLiteral( "width" ) ).toInt();
		const int h = request.value( QStringLiteral( "height" ) ).toInt();
		if( !mw || w <= 0 || h <= 0 )
		{
			return errorResult( QStringLiteral( "resize requires positive width/height" ) );
		}
		mw->resize( w, h );
		QJsonObject result;
		result["width"] = mw->width();
		result["height"] = mw->height();
		return okResult( result );
	}
	if( cmd == QStringLiteral( "add_track" ) )
	{
		return cmdAddTrack( request );
	}
	if( cmd == QStringLiteral( "add_note" ) )
	{
		return cmdAddNote( request );
	}
	if( cmd == QStringLiteral( "save_project" ) )
	{
		return cmdSaveProject( request );
	}
	if( cmd == QStringLiteral( "list_notes" ) )
	{
		return cmdListNotes( request );
	}
	if( cmd == QStringLiteral( "remove_note" ) )
	{
		return cmdRemoveNote( request );
	}
	if( cmd == QStringLiteral( "move_note" ) )
	{
		return cmdMoveNote( request );
	}
	if( cmd == QStringLiteral( "set_track_volume" ) )
	{
		return cmdSetTrackVolume( request );
	}
	if( cmd == QStringLiteral( "set_track_mute" ) )
	{
		return cmdSetTrackMute( request );
	}
	if( cmd == QStringLiteral( "set_master_volume" ) )
	{
		return cmdSetMasterVolume( request );
	}
	if( cmd == QStringLiteral( "add_automation" ) )
	{
		return cmdAddAutomation( request );
	}
	if( cmd == QStringLiteral( "list_params" ) )
	{
		return cmdListParams( request );
	}
	if( cmd == QStringLiteral( "set_param" ) )
	{
		return cmdSetParam( request );
	}
	if( cmd == QStringLiteral( "add_effect" ) )
	{
		return cmdAddEffect( request );
	}
	if( cmd == QStringLiteral( "set_instrument" ) )
	{
		return cmdSetInstrument( request );
	}
	if( cmd == QStringLiteral( "load_sample" ) )
	{
		return cmdLoadSample( request );
	}
	if( cmd == QStringLiteral( "set_humanize" ) )
	{
		return cmdSetHumanize( request );
	}
	if( cmd == QStringLiteral( "quit" ) )
	{
		quitAfterReply = true;
		return okResult( QJsonObject{} );
	}
	return errorResult( QStringLiteral(
		"unknown cmd '%1' (ping, status, screenshot, ui_tree, project_info, "
		"play, stop, record, render, render_status, config_get, config_set, "
		"open_project, add_track, add_note, save_project, list_notes, remove_note, move_note, "
		"set_track_volume, set_track_mute, set_master_volume, add_automation, list_params, set_param, add_effect, "
		"set_instrument, load_sample, set_humanize, activate_window, open_piano_roll, open_automation, open_settings, "
		"click_button, activate_action, click_tree_item, click_at, resize, quit)" ).arg( cmd ) );
}



QJsonObject ControlServer::cmdStatus()
{
	QJsonObject result;
	auto * song = Engine::getSong();
	auto * audio = Engine::audioEngine();
	result["playing"] = song->isPlaying();
	result["recording"] = song->isRecording();
	result["playMode"] = static_cast<int>( song->playMode() );
	result["tempo"] = static_cast<double>( song->getTempo() );
	const TimePos pos = song->getPlayPos( song->playMode() );
	result["positionBar"] = static_cast<int>( pos.getBar() );
	result["positionTick"] = static_cast<int>( pos.getTicks() );
	result["lengthBars"] = static_cast<int>( song->length() );
	result["sampleRate"] = static_cast<int>( audio->outputSampleRate() );
	result["audioDevice"] = audio->audioDevName();
	result["cpuLoad"] = audio->cpuLoad();
	result["supportsCapture"] = audio->audioDev()->supportsCapture();
	result["projectFile"] = song->projectFileName();

	const auto loud = audio->loudnessMeter().values();
	QJsonObject loudness;
	loudness["momentary"] = jsonNumber( loud.momentary );
	loudness["shortTerm"] = jsonNumber( loud.shortTerm );
	loudness["integrated"] = jsonNumber( loud.integrated );
	loudness["truePeakDb"] = jsonNumber( loud.truePeakDb );
	loudness["loudnessRange"] = jsonNumber( loud.loudnessRange );
	result["loudness"] = loudness;

	result["rendering"] = m_renderer != nullptr;
	return result;
}



QJsonObject ControlServer::cmdScreenshot( const QJsonObject & params )
{
	const QString target = params.value( "target" ).toString( QStringLiteral( "main" ) );
	QWidget * widget = nullptr;
	if( target == QStringLiteral( "main" ) )
	{
		widget = getGUI() ? getGUI()->mainWindow() : nullptr;
	}
	else if( target == QStringLiteral( "songeditor" ) )
	{
		widget = getGUI() ? getGUI()->songEditor() : nullptr;
	}
	else if( target == QStringLiteral( "pianoroll" ) )
	{
		widget = getGUI() ? getGUI()->pianoRoll() : nullptr;
	}
	else
	{
		// Fall back to a visible top-level window whose title
		// contains the target (e.g. "Settings" for the modal
		// setup dialog).
		for( auto * top : QApplication::topLevelWidgets() )
		{
			if( top->isVisible() && top->windowTitle().contains(
					target, Qt::CaseInsensitive ) )
			{
				widget = top;
				break;
			}
		}
	}
	if( !widget )
	{
		return errorResult(
			QStringLiteral( "unknown screenshot target '%1'" ).arg( target ) );
	}

	QString path = params.value( "path" ).toString();
	if( path.isEmpty() )
	{
		path = QDir::temp().filePath( QStringLiteral( "3ms-control-shot-%1.png" )
			.arg( QDateTime::currentMSecsSinceEpoch() ) );
	}
	const QPixmap pixmap = widget->grab();
	if( pixmap.isNull() || !pixmap.save( path, "PNG" ) )
	{
		return errorResult( QStringLiteral( "failed to save screenshot to %1" ).arg( path ) );
	}

	QJsonObject result;
	result["path"] = path;
	result["width"] = pixmap.width();
	result["height"] = pixmap.height();
	result["target"] = target;
	return okResult( result );
}



QJsonObject ControlServer::widgetToJson( QWidget * widget, int depth, int & budget )
{
	QJsonObject node;
	node["class"] = QString::fromLatin1( widget->metaObject()->className() );
	node["name"] = widget->objectName();
	if( depth == 0 && !widget->windowTitle().isEmpty() )
	{
		node["title"] = widget->windowTitle();
	}
	if( auto * label = qobject_cast<QLabel *>( widget ) )
	{
		node["text"] = label->text();
	}
	else if( auto * button = qobject_cast<QAbstractButton *>( widget ) )
	{
		node["text"] = button->text();
	}
	else if( auto * combo = qobject_cast<QComboBox *>( widget ) )
	{
		node["currentText"] = combo->currentText();
	}
	node["visible"] = widget->isVisible();
	const QRect g = widget->geometry();
	node["geom"] = QJsonArray{ g.x(), g.y(), g.width(), g.height() };

	if( budget > 0 && depth < 14 && !widget->children().isEmpty() )
	{
		QJsonArray children;
		for( auto * childObj : widget->children() )
		{
			if( budget <= 0 )
			{
				break;
			}
			if( auto * childWidget = qobject_cast<QWidget *>( childObj ) )
			{
				children.append( widgetToJson( childWidget, depth + 1, budget ) );
			}
		}
		node["children"] = children;
	}
	--budget;
	return node;
}



QJsonObject ControlServer::cmdUiTree( const QJsonObject & params )
{
	auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;
	QJsonObject result;
	if( !mw )
	{
		result["error"] = QStringLiteral( "main window unavailable" );
		return result;
	}
	const QJsonValue budgetValue = params.value( QStringLiteral( "budget" ) );
	int budget = budgetValue.isUndefined()
		? 3000 : static_cast<int>( budgetValue.toDouble() );
	budget = qBound( 50, budget, 20000 );
	const int before = budget;
	result["tree"] = widgetToJson( mw, 0, budget );
	result["truncated"] = budget <= 0;
	result["nodes"] = before - budget;
	return result;
}



QJsonObject ControlServer::cmdProjectInfo()
{
	QJsonObject result;
	auto * song = Engine::getSong();
	result["projectFile"] = song->projectFileName();
	result["tempo"] = static_cast<double>( song->getTempo() );
	result["lengthBars"] = static_cast<int>( song->length() );
	result["positionBar"] = static_cast<int>(
		song->getPlayPos( song->playMode() ).getBar() );

	QJsonArray tracks;
	for( auto * track : song->tracks() )
	{
		QJsonObject t;
		t["name"] = track->name();
		t["type"] = trackTypeName( track->type() );
		t["muted"] = track->isMuted();
		t["solo"] = track->isSolo();
		t["groupParent"] = track->groupParent() ? track->groupParent()->name() : QString();
		t["groupCollapsed"] = track->groupCollapsed();
		QJsonArray clips;
		for( auto * clip : track->getClips() )
		{
			QJsonObject c;
			c["class"] = QString::fromLatin1( clip->metaObject()->className() );
			c["startTick"] = static_cast<int>( clip->startPosition() );
			c["lengthTicks"] = static_cast<int>( clip->length() );
			c["muted"] = clip->isMuted();
			if( auto * sampleClip = dynamic_cast<SampleClip *>( clip ) )
			{
				c["recordArmed"] = sampleClip->isRecord();
				c["sampleFile"] = sampleClip->sampleFile();
			}
			clips.append( c );
		}
		t["clips"] = clips;
		tracks.append( t );
	}
	result["tracks"] = tracks;
	return result;
}



QJsonObject ControlServer::cmdRender( const QJsonObject & params )
{
	if( m_renderer )
	{
		return errorResult( QStringLiteral( "a render is already running" ) );
	}
	const QString path = params.value( "path" ).toString();
	if( path.isEmpty() )
	{
		return errorResult( QStringLiteral( "render requires a 'path'" ) );
	}
	const QFileInfo info( path );
	if( !info.absoluteDir().exists() )
	{
		return errorResult( QStringLiteral( "output directory does not exist: %1" )
			.arg( info.absolutePath() ) );
	}

	auto * song = Engine::getSong();
	song->setExportLoop( false );
	const auto sampleRate =
		static_cast<sample_rate_t>( Engine::audioEngine()->outputSampleRate() );
	m_renderer = new RenderManager(
		OutputSettings{ sampleRate, 160,
			OutputSettings::BitDepth::Depth16Bit,
			OutputSettings::StereoMode::JointStereo },
		ProjectRenderer::ExportFileFormat::Wave, path );
	m_renderPath = path;
	m_renderFinished = false;
	m_renderProgress = 0;
	connect( m_renderer, &RenderManager::progressChanged, this,
		[this]( int progress ) { m_renderProgress = progress; } );
	connect( m_renderer, &RenderManager::finished, this, [this]() {
		m_renderFinished = true;
		delete m_renderer; // restores the live audio device
		m_renderer = nullptr;
	} );
	m_renderer->renderProject();
	return okResult( cmdRenderStatus() );
}



QJsonObject ControlServer::cmdRenderStatus()
{
	QJsonObject result;
	result["rendering"] = m_renderer != nullptr;
	result["finished"] = m_renderFinished;
	result["progress"] = m_renderProgress;
	result["path"] = m_renderPath;
	if( m_renderFinished )
	{
		result["exists"] = QFileInfo::exists( m_renderPath );
	}
	return result;
}



QJsonObject ControlServer::cmdAddTrack( const QJsonObject & params )
{
	static const QHash<QString, Track::Type> typeMap = {
		{ QStringLiteral( "instrument" ), Track::Type::Instrument },
		{ QStringLiteral( "sample" ), Track::Type::Sample },
		{ QStringLiteral( "automation" ), Track::Type::Automation },
		{ QStringLiteral( "group" ), Track::Type::Group },
		{ QStringLiteral( "pattern" ), Track::Type::Pattern },
	};
	const QString typeName = params.value( QStringLiteral( "type" ) ).toString( QStringLiteral( "instrument" ) ).toLower();
	const auto it = typeMap.constFind( typeName );
	if( it == typeMap.constEnd() )
	{
		return errorResult( QStringLiteral(
			"unknown track type '%1' (instrument, sample, automation, group, pattern)" )
			.arg( typeName ) );
	}

	auto * track = Track::create( it.value(), Engine::getSong() );
	if( track == nullptr )
	{
		return errorResult( QStringLiteral( "failed to create track" ) );
	}

	QString instrumentName;
	if( track->type() == Track::Type::Instrument )
	{
		instrumentName = params.value( QStringLiteral( "instrument" ) ).toString();
		if( !instrumentName.isEmpty() )
		{
			auto * itrack = dynamic_cast<InstrumentTrack *>( track );
			if( itrack == nullptr || itrack->loadInstrument( instrumentName ) == nullptr )
			{
				return errorResult( QStringLiteral(
					"failed to load instrument '%1'" ).arg( instrumentName ) );
			}
		}
	}

	// Set the requested name after loading the instrument:
	// loadInstrument renames the track to the instrument's name.
	const QString name = params.value( QStringLiteral( "name" ) ).toString();
	if( !name.isEmpty() )
	{
		track->setName( name );
	}

	QJsonObject result;
	result["name"] = track->name();
	result["type"] = trackTypeName( track->type() );
	if( !instrumentName.isEmpty() )
	{
		result["instrument"] = instrumentName;
	}
	const auto & tracks = Engine::getSong()->tracks();
	result["index"] = static_cast<int>( std::find( tracks.begin(), tracks.end(), track ) - tracks.begin() );
	return okResult( result );
}




QJsonObject ControlServer::cmdAddNote( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "key" ) ) )
	{
		return errorResult( QStringLiteral( "add_note requires a 'key' (MIDI note number 0-127)" ) );
	}
	const int key = params.value( QStringLiteral( "key" ) ).toInt();
	if( key < 0 || key > 127 )
	{
		return errorResult( QStringLiteral( "key out of range 0-127: %1" ).arg( key ) );
	}
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );
	const int pos = params.value( QStringLiteral( "pos" ) ).toInt( 0 );
	const int len = params.value( QStringLiteral( "len" ) ).toInt( 48 );
	const int vol = params.value( QStringLiteral( "vol" ) ).toInt( 100 );
	const int pan = params.value( QStringLiteral( "pan" ) ).toInt( 0 );

	// Resolve target track: by name (case-insensitive) or trackIndex.
	InstrumentTrack * itrack = nullptr;
	const QString trackName = params.value( QStringLiteral( "track" ) ).toString();
	const auto & tracks = Engine::getSong()->tracks();
	if( params.contains( QStringLiteral( "trackIndex" ) ) )
	{
		const int idx = params.value( QStringLiteral( "trackIndex" ) ).toInt();
		if( idx < 0 || idx >= static_cast<int>( tracks.size() ) )
		{
			return errorResult( QStringLiteral( "trackIndex out of range: %1" ).arg( idx ) );
		}
		itrack = dynamic_cast<InstrumentTrack *>( tracks[idx] );
	}
	else
	{
		for( auto * track : tracks )
		{
			if( trackName.isEmpty() || track->name().compare( trackName, Qt::CaseInsensitive ) == 0 )
			{
				itrack = dynamic_cast<InstrumentTrack *>( track );
				if( itrack != nullptr )
				{
					break;
				}
			}
		}
	}
	if( itrack == nullptr )
	{
		return errorResult( QStringLiteral(
			"no instrument track found (track '%1')" ).arg( trackName ) );
	}

	// Find the MidiClip starting at clipPos, or create one there.
	MidiClip * clip = nullptr;
	for( auto * c : itrack->getClips() )
	{
		if( auto * mc = dynamic_cast<MidiClip *>( c ) )
		{
			if( static_cast<int>( mc->startPosition() ) == clipPos )
			{
				clip = mc;
				break;
			}
		}
	}
	if( clip == nullptr )
	{
		clip = dynamic_cast<MidiClip *>( itrack->createClip( TimePos( clipPos ) ) );
	}
	if( clip == nullptr )
	{
		return errorResult( QStringLiteral( "failed to create MidiClip" ) );
	}

	const int neededLen = pos + len;
	if( static_cast<int>( clip->length() ) < neededLen )
	{
		clip->changeLength( TimePos( neededLen ) );
	}

	const Note note( TimePos( len ), TimePos( pos ), key,
		static_cast<volume_t>( std::clamp( vol, 0, 200 ) ),
		static_cast<panning_t>( std::clamp( pan, -100, 100 ) ) );
	clip->addNote( note, false );

	QJsonObject result;
	result["track"] = itrack->name();
	result["clipPos"] = clipPos;
	result["key"] = key;
	result["pos"] = pos;
	result["len"] = len;
	result["notes"] = static_cast<int>( clip->notes().size() );
	return okResult( result );
}




QJsonObject ControlServer::cmdSaveProject( const QJsonObject & params )
{
	const QString path = params.value( QStringLiteral( "path" ) ).toString();
	if( path.isEmpty() )
	{
		return errorResult( QStringLiteral( "save_project requires a 'path'" ) );
	}
	if( !Engine::getSong()->saveProjectFile( path ) )
	{
		return errorResult( QStringLiteral( "failed to save project to '%1'" ).arg( path ) );
	}
	QJsonObject result;
	result["path"] = path;
	return okResult( result );
}




QJsonObject ControlServer::cmdConfigGet( const QJsonObject & params )
{
	const QString group = params.value( "group" ).toString();
	const QString key = params.value( "key" ).toString();
	QJsonObject result;
	result["group"] = group;
	result["key"] = key;
	result["value"] = ConfigManager::inst()->value( group, key );
	return okResult( result );
}



QJsonObject ControlServer::cmdConfigSet( const QJsonObject & params )
{
	const QString group = params.value( "group" ).toString();
	const QString key = params.value( "key" ).toString();
	const QString value = params.value( "value" ).toString();
	if( group.isEmpty() || key.isEmpty() )
	{
		return errorResult( QStringLiteral( "config_set requires group and key" ) );
	}
	ConfigManager::inst()->setValue( group, key, value );
	applyConfigSideEffects( group, key, value );

	QJsonObject result;
	result["group"] = group;
	result["key"] = key;
	result["value"] = ConfigManager::inst()->value( group, key );
	return okResult( result );
}



void ControlServer::applyConfigSideEffects( const QString & group,
	const QString & key, const QString & value )
{
	auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;

	// Audio device settings consumed at device construction:
	// recreate the device live, mirroring SetupDialog::accept().
	if( group == QStringLiteral( "audioengine" )
		&& ( key == QStringLiteral( "audiodev" )
			|| key == QStringLiteral( "samplerate" )
			|| key == QStringLiteral( "pipewireinput" )
			|| key == QStringLiteral( "pipewirequantum" ) )
		&& Engine::audioEngine() && !Engine::getSong()->isExporting() )
	{
		Engine::audioEngine()->setAudioDevice( nullptr, true );
		if( mw )
		{
			mw->applyCavaSettings();
		}
		return;
	}

	if( group == QStringLiteral( "paths" ) && key == QStringLiteral( "backgroundtheme" ) && mw )
	{
		ConfigManager::inst()->setBackgroundPicFile( value );
		mw->applyWorkspaceBackground();
		return;
	}

	if( !mw )
	{
		return;
	}

	if( group == QStringLiteral( "ui" )
		&& ( key.startsWith( QStringLiteral( "bgalpha_" ) ) ) )
	{
		mw->refreshSubWindowBackgrounds();
	}
	else if( group == QStringLiteral( "ui" )
		&& ( key == QStringLiteral( "cavaenabled" )
			|| key == QStringLiteral( "cavabars" )
			|| key == QStringLiteral( "cavasensitivity" ) ) )
	{
		mw->applyCavaSettings();
	}
	else if( group == QStringLiteral( "tooltips" ) && key == QStringLiteral( "disabled" ) )
	{
		if( value.toInt() )
		{
			qApp->installEventFilter( mw );
		}
		else
		{
			qApp->removeEventFilter( mw );
		}
		QToolTip::hideText();
	}
}

bool ControlServer::activateWindowByTitle( const QString & titleSubstring,
	QString & outTitle )
{
	auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;
	if( !mw )
	{
		return false;
	}
	// MainWindow drives tabbed activation from its TabBar
	// currentChanged handler; go through the tab so the
	// custom settle logic runs.
	if( auto * tabBar = mw->workspace()->findChild<QTabBar *>() )
	{
		for( int i = 0; i < tabBar->count(); ++i )
		{
			if( tabBar->tabText( i ).contains( titleSubstring,
					Qt::CaseInsensitive ) )
			{
				tabBar->setCurrentIndex( i );
				outTitle = tabBar->tabText( i );
				return true;
			}
		}
	}
	for( auto * sub : mw->workspace()->subWindowList() )
	{
		if( sub->windowTitle().contains( titleSubstring,
				Qt::CaseInsensitive ) )
		{
			sub->show();
			mw->workspace()->setActiveSubWindow( sub );
			outTitle = sub->windowTitle();
			return true;
		}
	}
	return false;
}



static Track * resolveTrackByParams( const QJsonObject & params, QString & error )
{
	const auto & tracks = Engine::getSong()->tracks();
	if( params.contains( QStringLiteral( "trackIndex" ) ) )
	{
		const int idx = params.value( QStringLiteral( "trackIndex" ) ).toInt();
		if( idx < 0 || idx >= static_cast<int>( tracks.size() ) )
		{
			error = QStringLiteral( "trackIndex out of range: %1" ).arg( idx );
			return nullptr;
		}
		return tracks[idx];
	}
	const QString name = params.value( QStringLiteral( "track" ) ).toString();
	if( name.isEmpty() )
	{
		error = QStringLiteral( "requires 'track' (name) or 'trackIndex'" );
		return nullptr;
	}
	for( auto * track : tracks )
	{
		if( track->name().compare( name, Qt::CaseInsensitive ) == 0 )
		{
			return track;
		}
	}
	error = QStringLiteral( "no track named '%1'" ).arg( name );
	return nullptr;
}




static InstrumentTrack * resolveInstrumentTrack( const QJsonObject & params, QString & error )
{
	Track * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return nullptr;
	}
	auto * itrack = dynamic_cast<InstrumentTrack *>( track );
	if( itrack == nullptr )
	{
		error = QStringLiteral( "track '%1' is not an instrument track" ).arg( track->name() );
	}
	return itrack;
}




static MidiClip * findMidiClipAt( InstrumentTrack * itrack, int clipPos )
{
	for( auto * c : itrack->getClips() )
	{
		if( auto * mc = dynamic_cast<MidiClip *>( c ) )
		{
			if( static_cast<int>( mc->startPosition() ) == clipPos )
			{
				return mc;
			}
		}
	}
	return nullptr;
}




QJsonObject ControlServer::cmdListNotes( const QJsonObject & params )
{
	QString error;
	auto * itrack = resolveInstrumentTrack( params, error );
	if( itrack == nullptr )
	{
		return errorResult( error );
	}
	const bool hasClipPos = params.contains( QStringLiteral( "clipPos" ) );
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );

	QJsonArray notes;
	for( auto * c : itrack->getClips() )
	{
		auto * mc = dynamic_cast<MidiClip *>( c );
		if( mc == nullptr )
		{
			continue;
		}
		const int start = static_cast<int>( mc->startPosition() );
		if( hasClipPos && start != clipPos )
		{
			continue;
		}
		for( const auto * note : mc->notes() )
		{
			QJsonObject n;
			n["clipPos"] = start;
			n["key"] = note->key();
			n["pos"] = static_cast<int>( note->pos() );
			n["len"] = static_cast<int>( note->length() );
			n["vol"] = static_cast<int>( note->getVolume() );
			n["pan"] = static_cast<int>( note->getPanning() );
			notes.append( n );
		}
	}
	QJsonObject result;
	result["track"] = itrack->name();
	result["notes"] = notes;
	result["count"] = notes.size();
	return okResult( result );
}




QJsonObject ControlServer::cmdRemoveNote( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "key" ) ) )
	{
		return errorResult( QStringLiteral( "remove_note requires a 'key'" ) );
	}
	const int key = params.value( QStringLiteral( "key" ) ).toInt();
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );
	const int pos = params.value( QStringLiteral( "pos" ) ).toInt( 0 );

	QString error;
	auto * itrack = resolveInstrumentTrack( params, error );
	if( itrack == nullptr )
	{
		return errorResult( error );
	}
	auto * clip = findMidiClipAt( itrack, clipPos );
	if( clip == nullptr )
	{
		return errorResult( QStringLiteral( "no MidiClip at clipPos %1" ).arg( clipPos ) );
	}
	for( const auto * note : clip->notes() )
	{
		if( note->key() == key && static_cast<int>( note->pos() ) == pos )
		{
			clip->removeNote( const_cast<Note*>( note ) );
			QJsonObject result;
			result["track"] = itrack->name();
			result["clipPos"] = clipPos;
			result["key"] = key;
			result["pos"] = pos;
			result["notes"] = static_cast<int>( clip->notes().size() );
			return okResult( result );
		}
	}
	return errorResult( QStringLiteral( "no note key %1 at pos %2 in clip %3" )
		.arg( key ).arg( pos ).arg( clipPos ) );
}




QJsonObject ControlServer::cmdMoveNote( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "key" ) ) || !params.contains( QStringLiteral( "pos" ) ) )
	{
		return errorResult( QStringLiteral( "move_note requires 'key' and 'pos' of the note to move" ) );
	}
	const int key = params.value( QStringLiteral( "key" ) ).toInt();
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );
	const int pos = params.value( QStringLiteral( "pos" ) ).toInt( 0 );

	QString error;
	auto * itrack = resolveInstrumentTrack( params, error );
	if( itrack == nullptr )
	{
		return errorResult( error );
	}
	auto * clip = findMidiClipAt( itrack, clipPos );
	if( clip == nullptr )
	{
		return errorResult( QStringLiteral( "no MidiClip at clipPos %1" ).arg( clipPos ) );
	}

	const Note * found = nullptr;
	for( const auto * note : clip->notes() )
	{
		if( note->key() == key && static_cast<int>( note->pos() ) == pos )
		{
			found = note;
			break;
		}
	}
	if( found == nullptr )
	{
		return errorResult( QStringLiteral( "no note key %1 at pos %2 in clip %3" )
			.arg( key ).arg( pos ).arg( clipPos ) );
	}

	Note moved = *found;
	clip->removeNote( const_cast<Note*>( found ) );
	if( params.contains( QStringLiteral( "newKey" ) ) )
	{
		moved.setKey( params.value( QStringLiteral( "newKey" ) ).toInt() );
	}
	if( params.contains( QStringLiteral( "newPos" ) ) )
	{
		moved.setPos( TimePos( params.value( QStringLiteral( "newPos" ) ).toInt() ) );
	}
	if( params.contains( QStringLiteral( "len" ) ) )
	{
		moved.setLength( TimePos( params.value( QStringLiteral( "len" ) ).toInt() ) );
	}
	if( params.contains( QStringLiteral( "vol" ) ) )
	{
		moved.setVolume( static_cast<volume_t>(
			std::clamp( params.value( QStringLiteral( "vol" ) ).toInt(), 0, 200 ) ) );
	}
	if( params.contains( QStringLiteral( "pan" ) ) )
	{
		moved.setPanning( static_cast<panning_t>(
			std::clamp( params.value( QStringLiteral( "pan" ) ).toInt(), -100, 100 ) ) );
	}

	const int neededLen = static_cast<int>( moved.pos() ) + static_cast<int>( moved.length() );
	if( static_cast<int>( clip->length() ) < neededLen )
	{
		clip->changeLength( TimePos( neededLen ) );
	}
	clip->addNote( moved, false );

	QJsonObject result;
	result["track"] = itrack->name();
	result["clipPos"] = clipPos;
	result["key"] = moved.key();
	result["pos"] = static_cast<int>( moved.pos() );
	result["len"] = static_cast<int>( moved.length() );
	result["notes"] = static_cast<int>( clip->notes().size() );
	return okResult( result );
}




QJsonObject ControlServer::cmdSetTrackVolume( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "volume" ) ) )
	{
		return errorResult( QStringLiteral( "set_track_volume requires a 'volume'" ) );
	}
	const float volume = static_cast<float>( params.value( QStringLiteral( "volume" ) ).toDouble() );

	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}

	float applied = 0.f;
	if( auto * itrack = dynamic_cast<InstrumentTrack *>( track ) )
	{
		itrack->setVolume( static_cast<int>( volume ) );
		applied = static_cast<float>( itrack->getVolume() );
	}
	else if( auto * strack = dynamic_cast<SampleTrack *>( track ) )
	{
		strack->volumeModel()->setValue( volume );
		applied = strack->volumeModel()->value();
	}
	else
	{
		return errorResult( QStringLiteral( "track '%1' has no volume" ).arg( track->name() ) );
	}

	QJsonObject result;
	result["track"] = track->name();
	result["volume"] = static_cast<double>( applied );
	return okResult( result );
}




QJsonObject ControlServer::cmdSetTrackMute( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "muted" ) ) )
	{
		return errorResult( QStringLiteral( "set_track_mute requires a 'muted' boolean" ) );
	}
	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}
	track->setMuted( params.value( QStringLiteral( "muted" ) ).toBool() );

	QJsonObject result;
	result["track"] = track->name();
	result["muted"] = track->isMuted();
	return okResult( result );
}




QJsonObject ControlServer::cmdSetMasterVolume( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "volume" ) ) )
	{
		return errorResult( QStringLiteral( "set_master_volume requires a 'volume'" ) );
	}
	auto * song = Engine::getSong();
	song->setMasterVolume( params.value( QStringLiteral( "volume" ) ).toInt() );

	QJsonObject result;
	result["volume"] = song->masterVolume();
	return okResult( result );
}




QJsonObject ControlServer::cmdAddAutomation( const QJsonObject & params )
{
	const QString target = params.value( QStringLiteral( "target" ) ).toString();
	if( target.isEmpty() )
	{
		return errorResult( QStringLiteral( "add_automation requires a 'target' (masterVolume, trackVolume, trackPan)" ) );
	}
	const QJsonArray points = params.value( QStringLiteral( "points" ) ).toArray();
	if( points.isEmpty() )
	{
		return errorResult( QStringLiteral( "add_automation requires a non-empty 'points' array of [pos, value] pairs" ) );
	}
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );

	AutomatableModel * model = nullptr;
	QString targetDesc;
	auto * song = Engine::getSong();
	if( target == QStringLiteral( "masterVolume" ) )
	{
		model = song->masterVolumeModel();
		targetDesc = QStringLiteral( "masterVolume" );
	}
	else if( target == QStringLiteral( "trackVolume" ) || target == QStringLiteral( "trackPan" ) )
	{
		QString error;
		auto * track = resolveTrackByParams( params, error );
		if( track == nullptr )
		{
			return errorResult( error );
		}
		if( auto * itrack = dynamic_cast<InstrumentTrack *>( track ) )
		{
			model = ( target == QStringLiteral( "trackVolume" ) )
				? static_cast<AutomatableModel *>( itrack->volumeModel() )
				: static_cast<AutomatableModel *>( itrack->panningModel() );
		}
		else if( auto * strack = dynamic_cast<SampleTrack *>( track ) )
		{
			model = ( target == QStringLiteral( "trackVolume" ) )
				? static_cast<AutomatableModel *>( strack->volumeModel() )
				: static_cast<AutomatableModel *>( strack->panningModel() );
		}
		else
		{
			return errorResult( QStringLiteral( "track '%1' has no volume/pan model" ).arg( track->name() ) );
		}
		targetDesc = target + QStringLiteral( " of " ) + track->name();
	}
	else
	{
		return errorResult( QStringLiteral( "unknown target '%1' (masterVolume, trackVolume, trackPan)" ).arg( target ) );
	}

	// Find (or create) the song's automation track.
	Track * atrack = nullptr;
	for( auto * track : song->tracks() )
	{
		if( track->type() == Track::Type::Automation )
		{
			atrack = track;
			break;
		}
	}
	if( atrack == nullptr )
	{
		atrack = Track::create( Track::Type::Automation, song );
	}
	if( atrack == nullptr )
	{
		return errorResult( QStringLiteral( "failed to create automation track" ) );
	}

	// Find an existing AutomationClip at clipPos targeting this
	// model; otherwise create a new clip there (clips targeting
	// other models at the same position are left alone).
	AutomationClip * clip = nullptr;
	for( auto * c : atrack->getClips() )
	{
		if( auto * ac = dynamic_cast<AutomationClip *>( c ) )
		{
			if( static_cast<int>( ac->startPosition() ) == clipPos &&
				ac->firstObject() == model )
			{
				clip = ac;
				break;
			}
		}
	}
	if( clip == nullptr )
	{
		clip = dynamic_cast<AutomationClip *>( atrack->createClip( TimePos( clipPos ) ) );
	}
	if( clip == nullptr )
	{
		return errorResult( QStringLiteral( "failed to create AutomationClip" ) );
	}
	clip->addObject( model );

	const QString prog = params.value( QStringLiteral( "progression" ) ).toString( QStringLiteral( "linear" ) ).toLower();
	if( prog == QStringLiteral( "linear" ) )
	{
		clip->setProgressionType( AutomationClip::ProgressionType::Linear );
	}
	else if( prog == QStringLiteral( "discrete" ) )
	{
		clip->setProgressionType( AutomationClip::ProgressionType::Discrete );
	}
	else if( prog == QStringLiteral( "bezier" ) )
	{
		clip->setProgressionType( AutomationClip::ProgressionType::Bezier );
	}
	else if( prog == QStringLiteral( "cubic" ) || prog == QStringLiteral( "cubichermite" ) )
	{
		clip->setProgressionType( AutomationClip::ProgressionType::CubicHermite );
	}
	else
	{
		return errorResult( QStringLiteral( "unknown progression '%1'" ).arg( prog ) );
	}

	int maxPos = 0;
	for( const auto & pv : points )
	{
		int p = 0;
		float v = 0.f;
		if( pv.isArray() && pv.toArray().size() >= 2 )
		{
			p = pv.toArray().at( 0 ).toInt();
			v = static_cast<float>( pv.toArray().at( 1 ).toDouble() );
		}
		else if( pv.isObject() )
		{
			const auto obj = pv.toObject();
			p = obj.value( QStringLiteral( "pos" ) ).toInt();
			v = static_cast<float>( obj.value( QStringLiteral( "value" ) ).toDouble() );
		}
		else
		{
			return errorResult( QStringLiteral( "points must be [pos, value] pairs" ) );
		}
		clip->putValue( TimePos( p ), model->inverseScaledValue( v ), false );
		maxPos = std::max( maxPos, p );
	}
	const int len = params.value( QStringLiteral( "len" ) ).toInt( maxPos + 192 );
	if( static_cast<int>( clip->length() ) < len )
	{
		clip->changeLength( TimePos( len ) );
	}

	QJsonObject result;
	result["target"] = targetDesc;
	result["clipPos"] = clipPos;
	result["len"] = static_cast<int>( clip->length() );
	result["points"] = points.size();
	return okResult( result );
}




static bool modelIsDescendantOf( const Model * model, const Model * root )
{
	for( const Model * p = model; p != nullptr; p = p->parentModel() )
	{
		if( p == root )
		{
			return true;
		}
	}
	return false;
}




struct ParamCollector : public ModelVisitor
{
	std::vector<std::pair<AutomatableModel*, QString>> list;
	void visit( AutomatableModel & m ) override { list.emplace_back( &m, QStringLiteral( "float" ) ); }
	void visit( BoolModel & m ) override { list.emplace_back( &m, QStringLiteral( "bool" ) ); }
	void visit( IntModel & m ) override { list.emplace_back( &m, QStringLiteral( "int" ) ); }
	void visit( FloatModel & m ) override { list.emplace_back( &m, QStringLiteral( "float" ) ); }
	void visit( ComboBoxModel & m ) override { list.emplace_back( &m, QStringLiteral( "combo" ) ); }
	void visit( TempoSyncKnobModel & m ) override { list.emplace_back( &m, QStringLiteral( "tempo" ) ); }
};




static std::vector<std::pair<AutomatableModel*, QString>> collectParams( const std::vector<Model*> & roots )
{
	ParamCollector collector;
	for( auto * obj : Engine::projectJournal()->allObjects() )
	{
		auto * am = dynamic_cast<AutomatableModel *>( obj );
		if( am == nullptr )
		{
			continue;
		}
		bool inScope = false;
		for( const auto * root : roots )
		{
			if( modelIsDescendantOf( am, root ) )
			{
				inScope = true;
				break;
			}
		}
		if( inScope )
		{
			am->accept( collector );
		}
	}
	return collector.list;
}




static QJsonValue paramValueJson( AutomatableModel * model, const QString & type )
{
	if( type == QStringLiteral( "bool" ) )
	{
		return QJsonValue( static_cast<BoolModel *>( model )->value() );
	}
	if( type == QStringLiteral( "int" ) || type == QStringLiteral( "combo" ) )
	{
		return QJsonValue( static_cast<IntModel *>( model )->value() );
	}
	return QJsonValue( static_cast<double>( static_cast<FloatModel *>( model )->value() ) );
}




static bool resolveScopeRoots( Track * track, const QString & scope,
	const QJsonObject & params, std::vector<Model*> & roots,
	std::vector<Effect*> & effects, QString & error )
{
	if( scope == QStringLiteral( "instrument" ) )
	{
		auto * itrack = dynamic_cast<InstrumentTrack *>( track );
		if( itrack == nullptr || itrack->instrument() == nullptr )
		{
			error = QStringLiteral( "track '%1' has no instrument" ).arg( track->name() );
			return false;
		}
		roots = { itrack->instrument() };
		return true;
	}

	EffectChain * chain = nullptr;
	AudioBusHandle * bus = nullptr;
	if( auto * itrack = dynamic_cast<InstrumentTrack *>( track ) )
	{
		bus = itrack->audioBusHandle();
	}
	else if( auto * strack = dynamic_cast<SampleTrack *>( track ) )
	{
		bus = strack->audioBusHandle();
	}
	if( bus == nullptr )
	{
		error = QStringLiteral( "track '%1' has no audio bus" ).arg( track->name() );
		return false;
	}
	if( scope == QStringLiteral( "trackFx" ) )
	{
		chain = bus->effects();
	}
	else if( scope == QStringLiteral( "channelFx" ) )
	{
		const int ch = bus->nextMixerChannel();
		auto * mixer = Engine::mixer();
		if( mixer == nullptr || ch < 0 || ch >= mixer->numChannels() )
		{
			error = QStringLiteral( "invalid mixer channel %1" ).arg( ch );
			return false;
		}
		chain = &mixer->mixerChannel( ch )->m_fxChain;
	}
	else
	{
		error = QStringLiteral( "unknown scope '%1' (instrument, trackFx, channelFx)" ).arg( scope );
		return false;
	}
	if( chain == nullptr )
	{
		error = QStringLiteral( "track '%1' has no FX chain for scope '%2'" )
			.arg( track->name() ).arg( scope );
		return false;
	}
	effects = chain->effects();
	const int fxIndex = params.value( QStringLiteral( "effectIndex" ) ).toInt( -1 );
	for( int i = 0; i < static_cast<int>( effects.size() ); ++i )
	{
		if( fxIndex < 0 || fxIndex == i )
		{
			roots.push_back( effects[i] );
		}
	}
	return true;
}




QJsonObject ControlServer::cmdListParams( const QJsonObject & params )
{
	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}
	const QString scope = params.value( QStringLiteral( "scope" ) ).toString( QStringLiteral( "instrument" ) );
	std::vector<Model*> roots;
	std::vector<Effect*> effects;
	if( !resolveScopeRoots( track, scope, params, roots, effects, error ) )
	{
		return errorResult( error );
	}

	QJsonArray out;
	for( const auto & [model, type] : collectParams( roots ) )
	{
		QJsonObject e;
		e["path"] = model->fullDisplayName();
		e["name"] = model->displayName();
		e["type"] = type;
		e["value"] = paramValueJson( model, type );
		if( type == QStringLiteral( "int" ) || type == QStringLiteral( "combo" ) )
		{
			e["min"] = model->minValue<int>();
			e["max"] = model->maxValue<int>();
		}
		else if( type != QStringLiteral( "bool" ) )
		{
			e["min"] = static_cast<double>( model->minValue<float>() );
			e["max"] = static_cast<double>( model->maxValue<float>() );
		}
		if( scope != QStringLiteral( "instrument" ) )
		{
			// Tag effect ownership by ancestor lookup.
			for( int i = 0; i < static_cast<int>( effects.size() ); ++i )
			{
				if( modelIsDescendantOf( model, effects[i] ) )
				{
					e["effectIndex"] = i;
					e["effectName"] = effects[i]->descriptor()
						? effects[i]->descriptor()->name : QString();
					break;
				}
			}
		}
		out.append( e );
	}
	QJsonObject result;
	result["track"] = track->name();
	result["scope"] = scope;
	result["params"] = out;
	result["count"] = out.size();
	return okResult( result );
}




QJsonObject ControlServer::cmdSetParam( const QJsonObject & params )
{
	if( !params.contains( QStringLiteral( "param" ) ) || !params.contains( QStringLiteral( "value" ) ) )
	{
		return errorResult( QStringLiteral( "set_param requires 'param' and 'value'" ) );
	}
	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}
	const QString scope = params.value( QStringLiteral( "scope" ) ).toString( QStringLiteral( "instrument" ) );
	std::vector<Model*> roots;
	std::vector<Effect*> effects;
	if( !resolveScopeRoots( track, scope, params, roots, effects, error ) )
	{
		return errorResult( error );
	}

	const QString wanted = params.value( QStringLiteral( "param" ) ).toString();
	std::vector<std::pair<AutomatableModel*, QString>> matches;
	for( const auto & entry : collectParams( roots ) )
	{
		auto * model = entry.first;
		if( model->fullDisplayName().compare( wanted, Qt::CaseInsensitive ) == 0 ||
			model->displayName().compare( wanted, Qt::CaseInsensitive ) == 0 )
		{
			matches.push_back( entry );
		}
	}
	if( matches.empty() )
	{
		return errorResult( QStringLiteral(
			"no parameter '%1' in scope '%2' (use list_params)" ).arg( wanted ).arg( scope ) );
	}
	if( matches.size() > 1 )
	{
		return errorResult( QStringLiteral(
			"parameter '%1' is ambiguous (%2 matches) - use its full path from list_params" )
			.arg( wanted ).arg( static_cast<int>( matches.size() ) ) );
	}

	auto * model = matches[0].first;
	const QString & type = matches[0].second;
	const QJsonValue value = params.value( QStringLiteral( "value" ) );
	if( type == QStringLiteral( "bool" ) )
	{
		bool v = false;
		if( value.isBool() ) { v = value.toBool(); }
		else if( value.isDouble() ) { v = value.toDouble() != 0.0; }
		else
		{
			const QString s = value.toString().toLower();
			v = ( s == QStringLiteral( "true" ) || s == QStringLiteral( "1" ) || s == QStringLiteral( "on" ) );
		}
		static_cast<BoolModel *>( model )->setValue( v );
	}
	else if( type == QStringLiteral( "int" ) || type == QStringLiteral( "combo" ) )
	{
		static_cast<IntModel *>( model )->setValue( value.toInt() );
	}
	else
	{
		static_cast<FloatModel *>( model )->setValue( static_cast<float>( value.toDouble() ) );
	}

	QJsonObject result;
	result["track"] = track->name();
	result["scope"] = scope;
	result["param"] = model->fullDisplayName();
	result["value"] = paramValueJson( model, type );
	return okResult( result );
}




QJsonObject ControlServer::cmdAddEffect( const QJsonObject & params )
{
	const QString effectName = params.value( QStringLiteral( "effect" ) ).toString();
	if( effectName.isEmpty() )
	{
		return errorResult( QStringLiteral( "add_effect requires an 'effect' internal plugin name" ) );
	}
	const QString scope = params.value( QStringLiteral( "scope" ) ).toString( QStringLiteral( "trackFx" ) );
	if( scope != QStringLiteral( "trackFx" ) && scope != QStringLiteral( "channelFx" ) )
	{
		return errorResult( QStringLiteral( "unknown scope '%1' (trackFx, channelFx)" ).arg( scope ) );
	}

	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}

	EffectChain * chain = nullptr;
	AudioBusHandle * bus = nullptr;
	if( auto * itrack = dynamic_cast<InstrumentTrack *>( track ) )
	{
		bus = itrack->audioBusHandle();
	}
	else if( auto * strack = dynamic_cast<SampleTrack *>( track ) )
	{
		bus = strack->audioBusHandle();
	}
	if( bus == nullptr )
	{
		return errorResult( QStringLiteral( "track '%1' has no audio bus" ).arg( track->name() ) );
	}
	if( scope == QStringLiteral( "trackFx" ) )
	{
		chain = bus->effects();
	}
	else
	{
		const int ch = bus->nextMixerChannel();
		auto * mixer = Engine::mixer();
		if( mixer == nullptr || ch < 0 || ch >= mixer->numChannels() )
		{
			return errorResult( QStringLiteral( "invalid mixer channel %1" ).arg( ch ) );
		}
		chain = &mixer->mixerChannel( ch )->m_fxChain;
	}
	if( chain == nullptr )
	{
		return errorResult( QStringLiteral( "no FX chain for scope '%1'" ).arg( scope ) );
	}

	auto * effect = Effect::instantiate( effectName, chain, nullptr );
	if( effect == nullptr || !effect->isOkay() )
	{
		delete effect;
		return errorResult( QStringLiteral( "failed to load effect '%1'" ).arg( effectName ) );
	}
	chain->appendEffect( effect );

	QJsonObject result;
	result["track"] = track->name();
	result["scope"] = scope;
	result["effect"] = effect->descriptor() ? effect->descriptor()->name : effectName;
	result["index"] = static_cast<int>( chain->effects().size() ) - 1;
	return okResult( result );
}




QJsonObject ControlServer::cmdSetInstrument( const QJsonObject & params )
{
	const QString instrumentName = params.value( QStringLiteral( "instrument" ) ).toString();
	if( instrumentName.isEmpty() )
	{
		return errorResult( QStringLiteral( "set_instrument requires an 'instrument' internal plugin name" ) );
	}
	QString error;
	auto * itrack = resolveInstrumentTrack( params, error );
	if( itrack == nullptr )
	{
		return errorResult( error );
	}
	if( itrack->loadInstrument( instrumentName ) == nullptr )
	{
		return errorResult( QStringLiteral( "failed to load instrument '%1'" ).arg( instrumentName ) );
	}
	QJsonObject result;
	result["track"] = itrack->name();
	result["instrument"] = instrumentName;
	return okResult( result );
}




QJsonObject ControlServer::cmdLoadSample( const QJsonObject & params )
{
	const QString path = params.value( QStringLiteral( "path" ) ).toString();
	if( path.isEmpty() )
	{
		return errorResult( QStringLiteral( "load_sample requires a 'path'" ) );
	}
	const int clipPos = params.value( QStringLiteral( "clipPos" ) ).toInt( 0 );

	QString error;
	auto * track = resolveTrackByParams( params, error );
	if( track == nullptr )
	{
		return errorResult( error );
	}

	if( auto * strack = dynamic_cast<SampleTrack *>( track ) )
	{
		SampleClip * clip = nullptr;
		for( auto * c : strack->getClips() )
		{
			if( auto * sc = dynamic_cast<SampleClip *>( c ) )
			{
				if( static_cast<int>( sc->startPosition() ) == clipPos )
				{
					clip = sc;
					break;
				}
			}
		}
		if( clip == nullptr )
		{
			clip = dynamic_cast<SampleClip *>( strack->createClip( TimePos( clipPos ) ) );
		}
		if( clip == nullptr )
		{
			return errorResult( QStringLiteral( "failed to create SampleClip" ) );
		}
		clip->setSampleFile( path );
		QJsonObject result;
		result["track"] = track->name();
		result["path"] = path;
		result["clipPos"] = clipPos;
		return okResult( result );
	}

	if( auto * itrack = dynamic_cast<InstrumentTrack *>( track ) )
	{
		auto * inst = itrack->instrument();
		const QString descName = ( inst != nullptr && inst->descriptor() != nullptr )
			? inst->descriptor()->name : QString();
		if( descName != QStringLiteral( "audiofileprocessor" ) )
		{
			return errorResult( QStringLiteral(
				"track '%1' instrument is not AudioFileProcessor - use a sample track or an AFP instrument track" )
				.arg( track->name() ) );
		}
		inst->loadFile( path );
		QJsonObject result;
		result["track"] = track->name();
		result["path"] = path;
		result["via"] = QStringLiteral( "audiofileprocessor" );
		return okResult( result );
	}

	return errorResult( QStringLiteral( "track '%1' cannot load samples" ).arg( track->name() ) );
}




QJsonObject ControlServer::cmdSetHumanize( const QJsonObject & params )
{
	QString error;
	auto * itrack = resolveInstrumentTrack( params, error );
	if( itrack == nullptr )
	{
		return errorResult( error );
	}
	auto * hum = itrack->humanize();
	if( params.contains( QStringLiteral( "enabled" ) ) )
	{
		hum->setEnabled( params.value( QStringLiteral( "enabled" ) ).toBool() );
	}
	if( params.contains( QStringLiteral( "timing" ) ) )
	{
		hum->setTimingAmount( static_cast<float>( params.value( QStringLiteral( "timing" ) ).toDouble() ) );
	}
	if( params.contains( QStringLiteral( "volume" ) ) )
	{
		hum->setVolumeAmount( static_cast<float>( params.value( QStringLiteral( "volume" ) ).toDouble() ) );
	}
	if( params.contains( QStringLiteral( "pitch" ) ) )
	{
		hum->setPitchAmount( static_cast<float>( params.value( QStringLiteral( "pitch" ) ).toDouble() ) );
	}
	QJsonObject result;
	result["track"] = itrack->name();
	result["enabled"] = hum->isEnabled();
	result["timing"] = static_cast<double>( hum->timingAmount() );
	result["volume"] = static_cast<double>( hum->volumeAmount() );
	result["pitch"] = static_cast<double>( hum->pitchAmount() );
	return okResult( result );
}




QJsonObject ControlServer::cmdActivateWindow( const QJsonObject & params )
{
	const QString title = params.value( QStringLiteral( "title" ) ).toString();
	QString outTitle;
	if( title.isEmpty() || !activateWindowByTitle( title, outTitle ) )
	{
		return errorResult(
			QStringLiteral( "no window/tab matching '%1'" ).arg( title ) );
	}
	QJsonObject result;
	result["title"] = outTitle;
	return okResult( result );
}



QJsonObject ControlServer::cmdOpenPianoRoll( const QJsonObject & params )
{
	const QString trackName = params.value( QStringLiteral( "track" ) ).toString();
	const int clipIndex = params.value( QStringLiteral( "clipIndex" ) ).toInt();

	// Piano-Editable MidiClips live on the pattern store's
	// tracks (one per pattern position); find by track name.
	MidiClip * found = nullptr;
	QString foundTrack;
	int seen = 0;
	for( auto * track : Engine::patternStore()->tracks() )
	{
		if( !trackName.isEmpty()
			&& track->name().compare( trackName, Qt::CaseInsensitive ) != 0 )
		{
			continue;
		}
		for( auto * clip : track->getClips() )
		{
			if( auto * midiClip = dynamic_cast<MidiClip *>( clip ) )
			{
				if( seen == clipIndex )
				{
					found = midiClip;
					foundTrack = track->name();
				}
				++seen;
			}
		}
		if( found )
		{
			break;
		}
	}
	if( !found )
	{
		return errorResult( QStringLiteral(
			"no MidiClip found (track '%1', clipIndex %2)" )
			.arg( trackName ).arg( clipIndex ) );
	}

	auto * pr = getGUI()->pianoRoll();
	pr->setCurrentMidiClip( found );
	if( pr->parentWidget() )
	{
		pr->parentWidget()->show();
	}
	pr->show();
	QString tabTitle;
	activateWindowByTitle( QStringLiteral( "Piano" ), tabTitle );

	QJsonObject result;
	result["track"] = foundTrack;
	result["clip"] = found->name();
	result["tab"] = tabTitle;
	return okResult( result );
}



QJsonObject ControlServer::cmdOpenAutomation( const QJsonObject & params )
{
	const QString trackName = params.value( QStringLiteral( "track" ) ).toString();
	const int clipIndex = params.value( QStringLiteral( "clipIndex" ) ).toInt();

	AutomationClip * found = nullptr;
	QString foundTrack;
	int seen = 0;
	for( auto * track : Engine::getSong()->tracks() )
	{
		for( auto * clip : track->getClips() )
		{
			auto * autoClip = dynamic_cast<AutomationClip *>( clip );
			if( !autoClip )
			{
				continue;
			}
			if( !trackName.isEmpty()
				&& track->name().compare( trackName, Qt::CaseInsensitive ) != 0 )
			{
				continue;
			}
			if( seen == clipIndex )
			{
				found = autoClip;
				foundTrack = track->name();
			}
			++seen;
		}
		if( found )
		{
			break;
		}
	}
	if( !found )
	{
		return errorResult( QStringLiteral(
			"no AutomationClip found (track '%1', clipIndex %2)" )
			.arg( trackName ).arg( clipIndex ) );
	}

	getGUI()->automationEditor()->setCurrentClip( found );
	QString tabTitle;
	activateWindowByTitle( QStringLiteral( "Automation" ), tabTitle );

	QJsonObject result;
	result["track"] = foundTrack;
	result["clip"] = found->name();
	result["tab"] = tabTitle;
	return okResult( result );
}



QJsonObject ControlServer::cmdOpenSettings()
{
	auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;
	if( !mw )
	{
		return errorResult( QStringLiteral( "main window unavailable" ) );
	}
	// Queued: the dialog execs its own nested event loop, but
	// socket replies (and further commands) still flow.
	QMetaObject::invokeMethod( mw, "showSettingsDialog",
		Qt::QueuedConnection );
	return okResult( QJsonObject{ { QStringLiteral( "opened" ), true } } );
}



QJsonObject ControlServer::cmdClickButton( const QJsonObject & params )
{
	const QString text = params.value( QStringLiteral( "text" ) ).toString();
	const bool includeHidden = params.value( QStringLiteral( "includeHidden" ) ).toBool();
	const int index = qMax( 0, params.value( QStringLiteral( "index" ) ).toInt() );
	// Optional exact geometry match "x,y,w,h" (parent-relative,
	// as reported by ui_tree) - disambiguates icon-only buttons
	QRect wantGeom;
	bool useGeom = false;
	if( params.contains( QStringLiteral( "geom" ) ) )
	{
		const QStringList parts = params.value( QStringLiteral( "geom" ) ).toString().split( QLatin1Char( ',' ) );
		if( parts.size() == 4 )
		{
			wantGeom = QRect( parts[0].toInt(), parts[1].toInt(), parts[2].toInt(), parts[3].toInt() );
			useGeom = true;
		}
	}
	int seen = 0;
	for( auto * top : QApplication::topLevelWidgets() )
	{
		if( !top->isVisible() )
		{
			continue;
		}
		for( auto * button : top->findChildren<QAbstractButton *>() )
		{
			if( !includeHidden && !button->isVisible() )
			{
				continue;
			}
			if( !useGeom && button->text() != text )
			{
				continue;
			}
			if( useGeom && button->geometry() != wantGeom )
			{
				continue;
			}
			if( seen++ < index )
			{
				continue;
			}
			button->click();
			QJsonObject result;
			result["clicked"] = button->text();
			result["window"] = top->windowTitle();
			result["index"] = index;
			const QRect g = button->geometry();
			result["geom"] = QJsonArray{ g.x(), g.y(), g.width(), g.height() };
			return okResult( result );
		}
	}
	return errorResult(
		QStringLiteral( "no visible button with text '%1'" ).arg( text ) );
}



QJsonObject ControlServer::cmdActivateAction( const QJsonObject & params )
{
	const QString text = params.value( QStringLiteral( "text" ) ).toString();
	auto normalized = []( const QString & t ) {
		return QString( t ).remove( QLatin1Char( '&' ) );
	};
	// Exact match first, then a unique substring match
	QAction * found = nullptr;
	QString foundWindow;
	int candidates = 0;
	for( auto * top : QApplication::topLevelWidgets() )
	{
		if( !top->isVisible() )
		{
			continue;
		}
		for( auto * action : top->findChildren<QAction *>() )
		{
			if( !action->isEnabled() )
			{
				continue;
			}
			if( normalized( action->text() ) == text )
			{
				action->trigger();
				QJsonObject result;
				result["activated"] = text;
				result["window"] = top->windowTitle();
				return okResult( result );
			}
		}
	}
	for( auto * top : QApplication::topLevelWidgets() )
	{
		if( !top->isVisible() )
		{
			continue;
		}
		for( auto * action : top->findChildren<QAction *>() )
		{
			if( action->isEnabled() && normalized( action->text() ).contains( text ) )
			{
				found = action;
				foundWindow = top->windowTitle();
				++candidates;
			}
		}
	}
	if( found && candidates == 1 )
	{
		found->trigger();
		QJsonObject result;
		result["activated"] = normalized( found->text() );
		result["window"] = foundWindow;
		return okResult( result );
	}
	return errorResult(
		QStringLiteral( "no %1 action matching '%2'" )
			.arg( candidates > 1 ? QStringLiteral( "unique" ) : QStringLiteral( "visible" ) )
			.arg( text ) );
}



QJsonObject ControlServer::cmdClickTreeItem( const QJsonObject & params )
{
	const QString text = params.value( QStringLiteral( "text" ) ).toString();
	for( auto * top : QApplication::topLevelWidgets() )
	{
		if( !top->isVisible() )
		{
			continue;
		}
		for( auto * tree : top->findChildren<QTreeWidget *>() )
		{
			bool expanded = false;
			QTreeWidgetItem * match = nullptr;
			QTreeWidgetItemIterator it( tree );
			while( *it && !match )
			{
				QTreeWidgetItem * item = *it;
				++it;
				for( int c = 0; c < item->columnCount(); ++c )
				{
					if( item->text( c ) == text )
					{
						match = item;
						break;
					}
				}
			}
			if( !match )
			{
				QTreeWidgetItemIterator it2( tree );
				while( *it2 && !match )
				{
					QTreeWidgetItem * item = *it2;
					++it2;
					for( int c = 0; c < item->columnCount(); ++c )
					{
						if( item->text( c ).contains( text ) )
						{
							match = item;
							break;
						}
					}
				}
			}
			if( match )
			{
				// Reveal parents so parents-only visible items can match
				QTreeWidgetItem * parent = match->parent();
				while( parent )
				{
					parent->setExpanded( true );
					expanded = true;
					parent = parent->parent();
				}
				tree->setCurrentItem( match );
				tree->scrollToItem( match );
				emit tree->itemClicked( match, 0 );
				emit tree->itemDoubleClicked( match, 0 );
				QJsonObject result;
				result["clicked"] = text;
				result["item"] = match->text( 0 );
				result["window"] = top->windowTitle();
				result["parentsExpanded"] = expanded;
				return okResult( result );
			}
		}
		for( auto * list : top->findChildren<QListWidget *>() )
		{
			for( int r = 0; r < list->count(); ++r )
			{
				QListWidgetItem * item = list->item( r );
				if( item && ( item->text() == text || item->text().contains( text ) ) )
				{
					list->setCurrentRow( r );
					list->scrollToItem( item );
					emit list->itemClicked( item );
					emit list->itemDoubleClicked( item );
					QJsonObject result;
					result["clicked"] = text;
					result["item"] = item->text();
					result["window"] = top->windowTitle();
					return okResult( result );
				}
			}
		}
	}
	return errorResult(
		QStringLiteral( "no visible tree/list item matching '%1'" ).arg( text ) );
}



QJsonObject ControlServer::cmdClickAt( const QJsonObject & params )
{
	auto * mw = getGUI() ? getGUI()->mainWindow() : nullptr;
	if( !mw )
	{
		return errorResult( QStringLiteral( "main window unavailable" ) );
	}
	const int x = params.value( QStringLiteral( "x" ) ).toInt();
	const int y = params.value( QStringLiteral( "y" ) ).toInt();
	const int count = qMax( 1, params.value( QStringLiteral( "count" ) ).toInt( 1 ) );
	const QString btnName = params.value( QStringLiteral( "button" ) ).toString( QStringLiteral( "left" ) );
	const Qt::MouseButton button = btnName == QStringLiteral( "right" ) ? Qt::RightButton
		: btnName == QStringLiteral( "middle" ) ? Qt::MiddleButton : Qt::LeftButton;

	// Coordinates are in main-window space (same as screenshot)
	const QPoint globalPos = mw->mapToGlobal( QPoint( x, y ) );
	QWidget * target = QApplication::widgetAt( globalPos );
	if( !target )
	{
		return errorResult( QStringLiteral( "no widget at (%1,%2)" ).arg( x ).arg( y ) );
	}
	const Qt::KeyboardModifiers mods = Qt::NoModifier;
	QMouseEvent moveEv( QEvent::MouseMove, target->mapFromGlobal( globalPos ), globalPos, Qt::NoButton, Qt::NoButton, mods );
	QCoreApplication::sendEvent( target, &moveEv );
	// Hovering may reveal the actual button (e.g. Carla rack slot
	// "+" buttons); re-resolve the widget under the cursor
	if( QWidget * hovered = QApplication::widgetAt( globalPos ) )
	{
		target = hovered;
	}
	// Deliver to the deepest child containing the point even if
	// hidden (hover-only buttons never become the widgetAt target
	// when the synthetic move does not produce real enter events)
	for( auto * child : target->findChildren<QWidget *>() )
	{
		const QRect globalRect( child->mapToGlobal( QPoint( 0, 0 ) ), child->size() );
		if( globalRect.contains( globalPos )
			&& child->rect().width() * child->rect().height()
				<= target->rect().width() * target->rect().height() )
		{
			target = child;
		}
	}
	const QPoint local = target->mapFromGlobal( globalPos );
	for( int i = 0; i < count; ++i )
	{
		QMouseEvent pressEv( i + 1 == count && count > 1 ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress,
			local, globalPos, button, button, mods );
		QCoreApplication::sendEvent( target, &pressEv );
		QMouseEvent releaseEv( QEvent::MouseButtonRelease, local, globalPos, button, Qt::NoButton, mods );
		QCoreApplication::sendEvent( target, &releaseEv );
	}
	QJsonObject result;
	result["x"] = x;
	result["y"] = y;
	result["widget"] = QString::fromLatin1( target->metaObject()->className() );
	result["text"] = target->objectName();
	return okResult( result );
}

} // namespace lmms::gui
