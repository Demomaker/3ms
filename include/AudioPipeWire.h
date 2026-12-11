/*
 * AudioPipeWire.h - support for PipeWire audio
 *
 * Copyright (c) 2026 LMMS Developers
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_AUDIO_PIPEWIRE_H
#define LMMS_AUDIO_PIPEWIRE_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_PIPEWIRE

#include <pipewire/pipewire.h>

#include <QSemaphore>
#include <QThread>

#include <cstdint>

#include "AudioDevice.h"
#include "AudioDeviceSetupWidget.h"
#include "LmmsCommonMacros.h"

namespace lmms
{

//! Native PipeWire playback backend. Mirrors AudioPulseAudio's structure:
//! a dedicated thread runs the PipeWire main loop, the stream process
//! callback renders directly into PipeWire's interleaved F32 buffers, and
//! if no PipeWire daemon is reachable the thread falls back to rendering
//! (and discarding) buffers so the audio graph keeps running silently.
class AudioPipeWire : public QThread, public AudioDevice
{
	Q_OBJECT
public:
	AudioPipeWire( bool & _success_ful, AudioEngine* audioEngine );

	inline static QString name()
	{
		return QT_TRANSLATE_NOOP( "AudioDeviceSetupWidget", "PipeWire" );
	}

	class setupWidget : public gui::AudioDeviceSetupWidget
	{
	public:
		setupWidget( QWidget * _parent );

		void saveSettings() override;
	};

	void streamProcessCallback();
	void signalConnected( bool connected );

private:
	void startProcessingImpl() override;
	void stopProcessingImpl() override;
	void run() override;

	bool connectStream();

	static void onStreamProcess( void * userdata ) noexcept LMMS_NONBLOCKING;
	static void onStreamStateChanged( void * userdata, pw_stream_state oldState,
		pw_stream_state state, const char * error ) noexcept LMMS_NONBLOCKING;
	static void onStreamParamChanged( void * userdata, uint32_t id,
		const struct spa_pod * param ) noexcept LMMS_NONBLOCKING;

	struct pw_main_loop * m_loop = nullptr;
	struct pw_context * m_context = nullptr;
	struct pw_core * m_core = nullptr;
	struct pw_stream * m_stream = nullptr;
	struct spa_hook m_streamListener = {};

	bool m_connected = false;
	QSemaphore m_connectedSemaphore;
	// Scratch buffer for format pods built in param_changed; kept as a
	// member so its storage outlives the asynchronous set_param call.
	uint8_t m_podBuffer[1024] = {};
};

} // namespace lmms

#endif // LMMS_HAVE_PIPEWIRE

#endif // LMMS_AUDIO_PIPEWIRE_H
