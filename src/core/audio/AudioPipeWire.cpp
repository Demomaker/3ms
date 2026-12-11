/*
 * AudioPipeWire.cpp - support for PipeWire audio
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

#include "AudioPipeWire.h"

#ifdef LMMS_HAVE_PIPEWIRE

#include <QDebug>
#include <QFormLayout>
#include <QLabel>
#include <QThread>

#include <algorithm>

#include <spa/param/audio/format.h>
#include <spa/param/audio/format-utils.h>

#include "AudioEngine.h"
#include "Engine.h"
#include "LmmsCommonMacros.h"

namespace lmms
{

// Overall budget for the stream to reach PW_STREAM_STATE_STREAMING after
// connecting. If the daemon is absent or never links the stream, the
// backend falls back to the discard loop (like AudioPulseAudio) instead
// of blocking the device thread forever.
static constexpr int CONNECT_TIMEOUT_MS = 5000;
static constexpr int CONNECT_POLL_MS = 10;

AudioPipeWire::AudioPipeWire( bool & _success_ful, AudioEngine* _audioEngine )
	: AudioDevice( DEFAULT_CHANNELS, _audioEngine )
{
	_success_ful = false;

	// pw_init is safe to call more than once. Like the PulseAudio backend,
	// the actual connection happens in run(); failure there degrades to
	// the discard loop rather than failing construction.
	pw_init( nullptr, nullptr );
	_success_ful = true;
}




void AudioPipeWire::startProcessingImpl()
{
	start( QThread::HighPriority );
}




void AudioPipeWire::stopProcessingImpl()
{
	if( m_loop )
	{
		pw_main_loop_quit( m_loop );
	}
	stopProcessingThread( this );
}




void AudioPipeWire::signalConnected( bool connected )
{
	if( !m_connected )
	{
		m_connected = connected;
		m_connectedSemaphore.release();
	}
}




void AudioPipeWire::onStreamStateChanged( void * userdata, pw_stream_state oldState,
	pw_stream_state state, const char * error ) noexcept LMMS_NONBLOCKING
{
	Q_UNUSED( oldState )
	auto * self = static_cast<AudioPipeWire *>( userdata );
	switch( state )
	{
	case PW_STREAM_STATE_STREAMING:
		qDebug( "PipeWire stream running" );
		self->signalConnected( true );
		break;
	case PW_STREAM_STATE_ERROR:
		qCritical() << "PipeWire stream error:" << ( error ? error : "unknown" );
		self->signalConnected( false );
		break;
	default:
		break;
	}
}




void AudioPipeWire::onStreamProcess( void * userdata ) noexcept LMMS_NONBLOCKING
{
	static_cast<AudioPipeWire *>( userdata )->streamProcessCallback();
}




void AudioPipeWire::onStreamParamChanged( void * userdata, uint32_t id,
	const struct spa_pod * param ) noexcept LMMS_NONBLOCKING
{
	auto * self = static_cast<AudioPipeWire *>( userdata );

	if( id == SPA_PARAM_EnumFormat && param )
	{
		// The session manager offered a format: accept it verbatim by
		// setting it as the stream's Format param. (With the exact
		// suggestion passed to pw_stream_connect most managers skip
		// this round-trip and send Format directly, but pw-media-session
		// based setups need these two steps.)
		struct spa_audio_info info = {};
		// spa_format_audio_parse returns >= 0 on success, negative on error
		if( spa_format_audio_parse( param, &info ) >= 0 && self->m_stream )
		{
			struct spa_pod_builder builder;
			spa_pod_builder_init( &builder, self->m_podBuffer,
				sizeof( self->m_podBuffer ) );
			const struct spa_pod * formatPod =
				spa_format_audio_build( &builder, 0, &info );
			if( formatPod )
			{
				pw_stream_set_param( self->m_stream,
					SPA_PARAM_Format, formatPod );
			}
		}
	}
	else if( id == SPA_PARAM_Format && self->m_stream )
	{
		// Format is configured; only now will the stream leave the
		// PAUSED state. Verified against WirePlumber: without this
		// activation the stream stays paused forever.
		pw_stream_set_active( self->m_stream, true );
	}
}




bool AudioPipeWire::connectStream()
{
	// Request a 2048-frame quantum (~46 ms at 44.1 kHz, roughly double
	// the PipeWire default) for scheduling slack: with timesharing-only
	// thread scheduling (e.g. in containers without rtkit access) the
	// default quantum xruns audibly under host load. The tradeoff is
	// playback latency; rendering is unaffected.
	const QByteArray latency = QByteArray::number( 2048 ) + "/"
		+ QByteArray::number( static_cast<int>( sampleRate() ) );
	auto * props = pw_properties_new( PW_KEY_MEDIA_TYPE, "Audio",
		PW_KEY_MEDIA_CATEGORY, "Playback",
		PW_KEY_MEDIA_ROLE, "Music",
		PW_KEY_NODE_LATENCY, latency.constData(),
		nullptr );

	m_stream = pw_stream_new( m_core, "3ms", props );
	if( !m_stream )
	{
		qCritical( "pw_stream_new() failed" );
		signalConnected( false );
		return false;
	}

	// Zero-initialized then assigned: pw_stream_events grows between
	// PipeWire versions, and designated initializers would trigger
	// -Wmissing-field-initializers (an error under USE_WERROR).
	static const struct pw_stream_events events = []() {
		struct pw_stream_events e = {};
		e.version = PW_VERSION_STREAM_EVENTS;
		e.state_changed = onStreamStateChanged;
		e.param_changed = onStreamParamChanged;
		e.process = onStreamProcess;
		return e;
	}();
	pw_stream_add_listener( m_stream, &m_streamListener, &events, this );

	// Suggest interleaved float32 at the engine sample rate as an
	// EnumFormat candidate. The pod object id must be
	// SPA_PARAM_EnumFormat: with id 0 the session manager ignores the
	// suggestion and the stream never leaves PAUSED (verified against
	// WirePlumber; pw-cat does the same). The manager then configures
	// the stream from this candidate - PipeWire resamples/converts
	// between stream and device as needed - and onStreamParamChanged
	// activates the stream once the Format param arrives.
	struct spa_audio_info info = {};
	info.media_type = SPA_MEDIA_TYPE_audio;
	info.media_subtype = SPA_MEDIA_SUBTYPE_raw;
	info.info.raw.format = SPA_AUDIO_FORMAT_F32;
	info.info.raw.rate = static_cast<uint32_t>( sampleRate() );
	info.info.raw.channels = channels();
	// DEFAULT_CHANNELS is 2; guard the fixed-size position array by
	// only filling the first two entries (channels() is clamped to
	// DEFAULT_CHANNELS in the constructor call path).
	if( channels() >= 1 )
	{
		info.info.raw.position[0] = SPA_AUDIO_CHANNEL_FL;
	}
	if( channels() >= 2 )
	{
		info.info.raw.position[1] = SPA_AUDIO_CHANNEL_FR;
	}

	struct spa_pod_builder builder;
	spa_pod_builder_init( &builder, m_podBuffer, sizeof( m_podBuffer ) );
	const struct spa_pod * params[1];
	params[0] = spa_format_audio_build( &builder, SPA_PARAM_EnumFormat, &info );
	if( !params[0] )
	{
		qCritical( "Building PipeWire format pod failed" );
		signalConnected( false );
		return false;
	}

	const int ret = pw_stream_connect( m_stream, PW_DIRECTION_OUTPUT,
		PW_ID_ANY, PW_STREAM_FLAG_AUTOCONNECT, params, 1 );
	if( ret < 0 )
	{
		qCritical() << "pw_stream_connect() failed:" << ret;
		signalConnected( false );
		return false;
	}

	return true;
}




void AudioPipeWire::run()
{
	auto discardLoop = [this]() {
		while( AudioDevice::isRunning() )
		{
			audioEngine()->renderNextPeriod();
		}
	};

	m_loop = pw_main_loop_new( nullptr );
	if( !m_loop )
	{
		qCritical( "pw_main_loop_new() failed" );
		discardLoop();
		return;
	}

	m_context = pw_context_new( pw_main_loop_get_loop( m_loop ), nullptr, 0 );
	if( !m_context )
	{
		qCritical( "pw_context_new() failed" );
		pw_main_loop_destroy( m_loop );
		m_loop = nullptr;
		discardLoop();
		return;
	}

	m_core = pw_context_connect( m_context, nullptr, 0 );
	if( !m_core )
	{
		qCritical( "pw_context_connect() failed (is PipeWire running?)" );
		pw_context_destroy( m_context );
		pw_main_loop_destroy( m_loop );
		m_context = nullptr;
		m_loop = nullptr;
		discardLoop();
		return;
	}

	m_connected = false;
	if( connectStream() )
	{
		int waitedMs = 0;
		while( !m_connectedSemaphore.tryAcquire() )
		{
			if( !AudioDevice::isRunning() )
			{
				signalConnected( false );
				break;
			}
			pw_loop_iterate( pw_main_loop_get_loop( m_loop ), CONNECT_POLL_MS );
			waitedMs += CONNECT_POLL_MS;
			if( waitedMs >= CONNECT_TIMEOUT_MS )
			{
				qCritical( "Timed out waiting for PipeWire stream to run" );
				signalConnected( false );
				break;
			}
		}
	}

	if( m_connected )
	{
		pw_main_loop_run( m_loop );
	}

	if( m_stream )
	{
		pw_stream_destroy( m_stream );
		m_stream = nullptr;
	}
	pw_core_disconnect( m_core );
	pw_context_destroy( m_context );
	pw_main_loop_destroy( m_loop );
	m_core = nullptr;
	m_context = nullptr;
	m_loop = nullptr;

	if( !m_connected )
	{
		discardLoop();
	}
}




void AudioPipeWire::streamProcessCallback()
{
	struct pw_buffer * buf = pw_stream_dequeue_buffer( m_stream );
	if( !buf )
	{
		return;
	}

	struct spa_data & data = buf->buffer->datas[0];
	if( data.data )
	{
		const uint32_t frameSize =
			sizeof( sample_t ) * static_cast<uint32_t>( channels() );
		uint32_t available = data.maxsize;
		if( buf->size > 0 )
		{
			available = std::min( available,
				static_cast<uint32_t>( buf->size ) );
		}
		const f_cnt_t frames =
			static_cast<f_cnt_t>( available / frameSize );
		const size_t offsetSamples = data.chunk
			? static_cast<size_t>( data.chunk->offset ) / sizeof( sample_t )
			: 0;
		auto * dst = static_cast<sample_t *>( data.data ) + offsetSamples;

		if( !AudioDevice::isRunning() )
		{
			std::fill_n( dst, static_cast<size_t>( frames ) * channels(),
				sample_t{0} );
		}
		else if( frames > 0 )
		{
			// AudioBufferView from an interleaved float pointer, as in
			// AudioPulseAudio::streamWriteCallback.
			audioEngine()->renderNextBuffer(
				{dst, channels(), frames});
		}

		if( data.chunk )
		{
			data.chunk->size = static_cast<uint32_t>( frames ) * frameSize;
		}
	}

	pw_stream_queue_buffer( m_stream, buf );
}




AudioPipeWire::setupWidget::setupWidget( QWidget * _parent ) :
	AudioDeviceSetupWidget( AudioPipeWire::name(), _parent )
{
	QFormLayout * form = new QFormLayout( this );

	auto * label = new QLabel(
		tr( "Uses the default PipeWire output device selected by your "
			"session manager (media role: Music)." ), this );
	label->setWordWrap( true );
	form->addRow( label );
}




void AudioPipeWire::setupWidget::saveSettings()
{
	// PipeWire routing is handled by the session manager; nothing to save.
}

} // namespace lmms

#endif // LMMS_HAVE_PIPEWIRE
