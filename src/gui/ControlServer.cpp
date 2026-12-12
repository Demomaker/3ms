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

#include <unistd.h>

#include <cmath>

#include <QAbstractButton>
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
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <QToolTip>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "LoudnessMeter.h"
#include "MainWindow.h"
#include "OutputSettings.h"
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
	if( cmd == QStringLiteral( "quit" ) )
	{
		quitAfterReply = true;
		return okResult( QJsonObject{} );
	}
	return errorResult( QStringLiteral(
		"unknown cmd '%1' (ping, status, screenshot, ui_tree, project_info, "
		"play, stop, record, render, render_status, config_get, config_set, "
		"open_project, resize, quit)" ).arg( cmd ) );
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

} // namespace lmms::gui
