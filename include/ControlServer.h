/*
 * ControlServer.h - local socket control interface for automation/agents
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

#ifndef LMMS_GUI_CONTROL_SERVER_H
#define LMMS_GUI_CONTROL_SERVER_H

#include <QHash>
#include <QObject>

class QLocalServer;
class QLocalSocket;

namespace lmms
{

class RenderManager;

namespace gui
{

//! @brief Opt-in local-socket control interface for scripts and AI
//! agents (started via `--control <path>` or `$3MS_CONTROL_SOCKET`).
//!
//! Speaks newline-delimited JSON: one request object per line
//! (`{"cmd": "status"}`), one reply object per line
//! (`{"ok": true, "result": {...}}`). The socket lives in the
//! user runtime dir with owner-only permissions in practice
//! (QLocalServer default), and the server only ever runs when
//! explicitly requested — it is a local code-execution-equivalent
//! for whoever can connect, so it must never be enabled by default.
//!
//! All commands execute on the GUI thread (the server object
//! lives there), so they may call the usual GUI/engine APIs.
class ControlServer : public QObject
{
	Q_OBJECT
public:
	explicit ControlServer( const QString & socketPath, QObject * parent = nullptr );
	~ControlServer() override;

	bool start();
	QString socketPath() const { return m_socketPath; }

private slots:
	void onNewConnection();
	void onReadyRead();
	void onDisconnected();

private:
	QJsonObject handleCommand( const QJsonObject & request, bool & quitAfterReply );
	QJsonObject cmdStatus();
	QJsonObject cmdScreenshot( const QJsonObject & params );
	QJsonObject cmdUiTree( const QJsonObject & params );
	QJsonObject cmdProjectInfo();
	QJsonObject cmdRender( const QJsonObject & params );
	QJsonObject cmdRenderStatus();
	QJsonObject cmdAddTrack( const QJsonObject & params );
	QJsonObject cmdAddNote( const QJsonObject & params );
	QJsonObject cmdSaveProject( const QJsonObject & params );
	QJsonObject cmdListNotes( const QJsonObject & params );
	QJsonObject cmdRemoveNote( const QJsonObject & params );
	QJsonObject cmdMoveNote( const QJsonObject & params );
	QJsonObject cmdSetTrackVolume( const QJsonObject & params );
	QJsonObject cmdSetTrackMute( const QJsonObject & params );
	QJsonObject cmdSetMasterVolume( const QJsonObject & params );
	QJsonObject cmdAddAutomation( const QJsonObject & params );
	QJsonObject cmdListParams( const QJsonObject & params );
	QJsonObject cmdSetParam( const QJsonObject & params );
	QJsonObject cmdAddEffect( const QJsonObject & params );
	QJsonObject cmdSetInstrument( const QJsonObject & params );
	QJsonObject cmdLoadSample( const QJsonObject & params );
	QJsonObject cmdSetHumanize( const QJsonObject & params );
	QJsonObject cmdConfigGet( const QJsonObject & params );
	QJsonObject cmdConfigSet( const QJsonObject & params );
	QJsonObject cmdActivateWindow( const QJsonObject & params );
	QJsonObject cmdOpenPianoRoll( const QJsonObject & params );
	QJsonObject cmdOpenAutomation( const QJsonObject & params );
	QJsonObject cmdOpenSettings();
	QJsonObject cmdClickButton( const QJsonObject & params );
	QJsonObject cmdActivateAction( const QJsonObject & params );
	QJsonObject cmdClickTreeItem( const QJsonObject & params );
	QJsonObject cmdClickAt( const QJsonObject & params );
	bool activateWindowByTitle( const QString & titleSubstring, QString & outTitle );
	void applyConfigSideEffects( const QString & group, const QString & key,
		const QString & value );
	QJsonObject widgetToJson( QWidget * widget, int depth, int & budget );

	QLocalServer * m_server = nullptr;
	QString m_socketPath;
	QHash<QLocalSocket *, QByteArray> m_buffers;

	RenderManager * m_renderer = nullptr;
	bool m_renderFinished = false;
	int m_renderProgress = 0;
	QString m_renderPath;
};

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_CONTROL_SERVER_H
