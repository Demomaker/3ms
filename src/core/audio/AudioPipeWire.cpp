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

#include <QComboBox>
#include <QDebug>
#include <QFormLayout>
#include <QLabel>
#include <QThread>

#include <algorithm>
#include <cstring>

#include <spa/param/audio/format.h>
#include <spa/param/audio/format-utils.h>

#include "AudioEngine.h"
#include "ConfigManager.h"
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

// spa_format_audio_parse/build exist only since PipeWire 0.3.65;
// older headers (e.g. Ubuntu 22.04's 0.3.48) provide the _raw_
// variants instead, and PipeWire >= 1.0 removed the _raw_ ones.
// Our pods are always raw audio, for which both produce identical
// results, so branch at compile time on the header version.
static int parseAudioFormat( const struct spa_pod * pod,
	struct spa_audio_info * info )
{
#if PW_CHECK_VERSION( 0, 3, 65 )
	return spa_format_audio_parse( pod, info );
#else
	return spa_format_audio_raw_parse( pod, &info->info.raw );
#endif
}

static const struct spa_pod * buildAudioFormat(
	struct spa_pod_builder * builder, uint32_t id,
	struct spa_audio_info * info )
{
#if PW_CHECK_VERSION( 0, 3, 65 )
	return spa_format_audio_build( builder, id, info );
#else
	return spa_format_audio_raw_build( builder, id, &info->info.raw );
#endif
}

//! Configured PipeWire quantum in frames. Smaller = lower latency
//! and smoother playhead updates (position arrives per period),
//! larger = more scheduling slack on loaded/timeshared systems.
static int pipeWireQuantum()
{
	const int quantum = ConfigManager::inst()->value(
		"audioengine", "pipewirequantum", "512" ).toInt();
	switch( quantum )
	{
	case 256:
	case 512:
	case 1024:
	case 2048:
		return quantum;
	default:
		return 512;
	}
}

AudioPipeWire::AudioPipeWire( bool & _success_ful, AudioEngine* _audioEngine )
	: AudioDevice( DEFAULT_CHANNELS, _audioEngine )
{
	_success_ful = false;

	// pw_init is safe to call more than once. Like the PulseAudio backend,
	// the actual connection happens in run(); failure there degrades to
	// the discard loop rather than failing construction.
	pw_init( nullptr, nullptr );

	m_playbackCallbacks = { this, nullptr, false };
	m_captureCallbacks = { this, nullptr, true };
	// A capture stream is attempted in run() whenever the daemon is
	// reachable; this must be set here because the GUI checks it
	// once when creating the Song Editor's record buttons. If the
	// capture stream fails, recording simply yields silence (the
	// failure is logged) - playback is unaffected.
	m_supportsCapture = true;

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
	const auto * cb = static_cast<const StreamCallbacks *>( userdata );
	auto * self = cb->self;
	if( cb->capture )
	{
		// Capture failures must not disturb playback (and must not
		// release the playback connection semaphore).
		if( state == PW_STREAM_STATE_STREAMING )
		{
			qDebug( "PipeWire capture stream running" );
		}
		else if( state == PW_STREAM_STATE_ERROR )
		{
			qWarning() << "PipeWire capture stream error:"
				<< ( error ? error : "unknown" )
				<< "- recording input unavailable";
		}
		return;
	}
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
	const auto * cb = static_cast<const StreamCallbacks *>( userdata );
	if( cb->capture )
	{
		cb->self->captureProcessCallback( cb->stream );
	}
	else
	{
		cb->self->streamProcessCallback( cb->stream );
	}
}




void AudioPipeWire::onStreamParamChanged( void * userdata, uint32_t id,
	const struct spa_pod * param ) noexcept LMMS_NONBLOCKING
{
	const auto * cb = static_cast<const StreamCallbacks *>( userdata );
	auto * self = cb->self;
	struct pw_stream * stream = cb->stream;

	if( id == SPA_PARAM_EnumFormat && param )
	{
		// The session manager offered a format: accept it verbatim by
		// setting it as the stream's Format param. (With the exact
		// suggestion passed to pw_stream_connect most managers skip
		// this round-trip and send Format directly, but pw-media-session
		// based setups need these two steps.)
		struct spa_audio_info info = {};
		// parseAudioFormat returns >= 0 on success, negative on error
		if( parseAudioFormat( param, &info ) >= 0 && stream )
		{
			if( cb->capture )
			{
				self->m_captureChannels = info.info.raw.channels;
			}
			struct spa_pod_builder builder;
			spa_pod_builder_init( &builder, self->m_podBuffer,
				sizeof( self->m_podBuffer ) );
			const struct spa_pod * formatPod =
				buildAudioFormat( &builder, 0, &info );
			if( formatPod )
			{
				// pw_stream_set_param only exists since
				// PipeWire 0.3.71+; pw_stream_update_params
				// is the portable equivalent present in
				// every version we support. The built pod
				// already carries the SPA_PARAM_Format id
				// (built with id 0 objects carry their type;
				// update_params sets it as the Format param
				// during negotiation).
				const struct spa_pod * params[] = { formatPod };
				pw_stream_update_params( stream, params, 1 );
			}
		}
	}
	else if( id == SPA_PARAM_Format && stream )
	{
		if( cb->capture && param )
		{
			struct spa_audio_info info = {};
			if( parseAudioFormat( param, &info ) >= 0 )
			{
				self->m_captureChannels = info.info.raw.channels;
			}
		}
		// Format is configured; only now will the stream leave the
		// PAUSED state. Verified against WirePlumber: without this
		// activation the stream stays paused forever.
		pw_stream_set_active( stream, true );
	}
}




bool AudioPipeWire::connectStream()
{
	// Request the configured quantum (Settings, default 512 frames
	// ~12 ms at 44.1 kHz). Smaller quanta lower latency and make
	// playhead updates arrive smoothly (position changes are
	// delivered per audio period); larger values give scheduling
	// slack on loaded/timeshared systems (e.g. containers without
	// rtkit access). Tradeoff is playback latency either way;
	// rendering is unaffected.
	const QByteArray latency = QByteArray::number( pipeWireQuantum() ) + "/"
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
	m_playbackCallbacks.stream = m_stream;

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
	pw_stream_add_listener( m_stream, &m_streamListener, &events, &m_playbackCallbacks );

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
	params[0] = buildAudioFormat( &builder, SPA_PARAM_EnumFormat, &info );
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



bool AudioPipeWire::connectCaptureStream()
{
	// Input stream linked by the session manager to the default
	// audio source (e.g. the microphone selected as default in
	// WirePlumber); no target node is forced. Failure here only
	// disables recording - playback keeps running.
	const QByteArray latency = QByteArray::number( pipeWireQuantum() ) + "/"
		+ QByteArray::number( static_cast<int>( sampleRate() ) );
	auto * props = pw_properties_new( PW_KEY_MEDIA_TYPE, "Audio",
		PW_KEY_MEDIA_CATEGORY, "Capture",
		PW_KEY_NODE_LATENCY, latency.constData(),
		nullptr );

	// Optional user-selected recording device (Settings): target it
	// by node name; empty means the session manager's default source.
	// Sink selections carry a "sink:" prefix and additionally need
	// stream.capture.sink=true, otherwise WirePlumber ignores the
	// target and links the default source instead (verified).
	QString targetDevice = ConfigManager::inst()->value(
		"audioengine", "pipewireinput" );
	bool captureSink = false;
	if( targetDevice.startsWith( QStringLiteral( "sink:" ) ) )
	{
		captureSink = true;
		targetDevice = targetDevice.mid( 5 );
	}
	const QByteArray targetObject = targetDevice.toUtf8();
	if( !targetObject.isEmpty() )
	{
		pw_properties_set( props, PW_KEY_TARGET_OBJECT, targetObject.constData() );
		if( captureSink )
		{
			pw_properties_set( props, "stream.capture.sink", "true" );
		}
	}

	m_captureStream = pw_stream_new( m_core, "3ms-capture", props );
	if( !m_captureStream )
	{
		qWarning( "PipeWire capture stream creation failed - "
			"recording input unavailable" );
		return false;
	}
	m_captureCallbacks.stream = m_captureStream;

	static const struct pw_stream_events events = []() {
		struct pw_stream_events e = {};
		e.version = PW_VERSION_STREAM_EVENTS;
		e.state_changed = onStreamStateChanged;
		e.param_changed = onStreamParamChanged;
		e.process = onStreamProcess;
		return e;
	}();
	pw_stream_add_listener( m_captureStream, &m_captureListener, &events, &m_captureCallbacks );

	// Same format suggestion as playback: interleaved F32 at the
	// engine sample rate; PipeWire converts between device and
	// stream formats as needed.
	struct spa_audio_info info = {};
	info.media_type = SPA_MEDIA_TYPE_audio;
	info.media_subtype = SPA_MEDIA_SUBTYPE_raw;
	info.info.raw.format = SPA_AUDIO_FORMAT_F32;
	info.info.raw.rate = static_cast<uint32_t>( sampleRate() );
	info.info.raw.channels = channels();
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
	params[0] = buildAudioFormat( &builder, SPA_PARAM_EnumFormat, &info );
	if( !params[0] )
	{
		qWarning( "Building PipeWire capture format pod failed - "
			"recording input unavailable" );
		pw_stream_destroy( m_captureStream );
		m_captureStream = nullptr;
		return false;
	}

	const int ret = pw_stream_connect( m_captureStream, PW_DIRECTION_INPUT,
		PW_ID_ANY, PW_STREAM_FLAG_AUTOCONNECT, params, 1 );
	if( ret < 0 )
	{
		qWarning() << "PipeWire capture stream connect failed:" << ret
			<< "- recording input unavailable";
		pw_stream_destroy( m_captureStream );
		m_captureStream = nullptr;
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
		// Non-blocking: capture starts when the main loop runs and
		// its state changes are handled by the capture callbacks.
		connectCaptureStream();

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

	if( m_captureStream )
	{
		pw_stream_destroy( m_captureStream );
		m_captureStream = nullptr;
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




void AudioPipeWire::streamProcessCallback( struct pw_stream * stream )
{
	struct pw_buffer * buf = pw_stream_dequeue_buffer( stream );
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
		// Fill only one quantum per callback. PipeWire hands out
		// large buffers (12288 frames); filling the whole buffer
		// makes the next callback wait until PW has consumed all
		// of it (~278 ms), which stalls rendering in bursts (and
		// makes the playhead jump in chunks). Verified with a
		// standalone client: chunk->size spans the full buffer.
		const f_cnt_t frames = std::min(
			static_cast<f_cnt_t>( available / frameSize ),
			static_cast<f_cnt_t>( pipeWireQuantum() ) );
		auto * dst = static_cast<sample_t *>( data.data );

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
			data.chunk->offset = 0;
			data.chunk->size = static_cast<uint32_t>( frames ) * frameSize;
		}
	}

	pw_stream_queue_buffer( stream, buf );
}



void AudioPipeWire::captureProcessCallback( struct pw_stream * stream )
{
	struct pw_buffer * buf = pw_stream_dequeue_buffer( stream );
	if( !buf )
	{
		return;
	}

	struct spa_data & data = buf->buffer->datas[0];
	if( data.data && AudioDevice::isRunning() )
	{
		const uint32_t inChannels = m_captureChannels
			? m_captureChannels
			: static_cast<uint32_t>( channels() );
		const uint32_t frameSize =
			sizeof( sample_t ) * inChannels;
		// For capture buffers, chunk->size holds the valid byte
		// count (buf->size stays 0 - verified with a standalone
		// capture client); maxsize is just the buffer capacity.
		uint32_t available = data.maxsize;
		if( data.chunk && data.chunk->size > 0 )
		{
			available = std::min( available,
				static_cast<uint32_t>( data.chunk->size ) );
		}
		else if( buf->size > 0 )
		{
			available = std::min( available,
				static_cast<uint32_t>( buf->size ) );
		}
		const f_cnt_t frames =
			static_cast<f_cnt_t>( available / frameSize );
		const size_t offsetSamples = data.chunk
			? static_cast<size_t>( data.chunk->offset ) / sizeof( sample_t )
			: 0;
		const auto * src = static_cast<const sample_t *>( data.data ) + offsetSamples;

		if( frames > 0 )
		{
			if( m_captureScratch.size() < static_cast<size_t>( frames ) )
			{
				m_captureScratch.resize( static_cast<size_t>( frames ) );
			}
			for( f_cnt_t i = 0; i < frames; ++i )
			{
				SampleFrame & frame = m_captureScratch[static_cast<size_t>( i )];
				if( inChannels >= 2 )
				{
					frame[0] = src[static_cast<size_t>( i ) * inChannels];
					frame[1] = src[static_cast<size_t>( i ) * inChannels + 1];
				}
				else
				{
					const sample_t value = src[i];
					frame[0] = value;
					frame[1] = value;
				}
			}
			// Same path AudioJack/AudioSdl use: the engine buffers
			// captured frames for SampleRecordHandle to consume.
			audioEngine()->pushInputFrames( m_captureScratch.data(), frames );
		}
	}

	pw_stream_queue_buffer( stream, buf );
}




namespace
{

struct InputDeviceInfo
{
	QString name;
	QString label;
	bool isSink = false;
};

//! @brief Enumerate PipeWire audio source nodes (microphones,
//! line inputs) via a short-lived registry connection on the
//! calling (GUI) thread. Returns empty if the daemon is absent.
QVector<InputDeviceInfo> queryInputDevices()
{
	QVector<InputDeviceInfo> devices;

	pw_init( nullptr, nullptr );
	auto * loop = pw_main_loop_new( nullptr );
	if( !loop )
	{
		return devices;
	}
	auto * context = pw_context_new( pw_main_loop_get_loop( loop ), nullptr, 0 );
	struct pw_core * core = context
		? pw_context_connect( context, nullptr, 0 ) : nullptr;
	if( !core )
	{
		if( context )
		{
			pw_context_destroy( context );
		}
		pw_main_loop_destroy( loop );
		return devices;
	}

	struct SyncState
	{
		bool done = false;
		int seq = -1;
	};
	SyncState syncState;
	auto * registry = pw_core_get_registry( core, PW_VERSION_REGISTRY, 0 );
	struct spa_hook registryListener = {};
	struct spa_hook coreListener = {};
	// NOTE: events structs must outlive the listeners (libpipewire
	// stores pointers to them in the hooks) - keep them at function
	// scope, not in inner blocks.
	struct pw_registry_events regEvents = {};
	regEvents.version = PW_VERSION_REGISTRY_EVENTS;
	regEvents.global =
		[]( void * data, uint32_t, uint32_t, const char * type,
			uint32_t, const struct spa_dict * props )
	{
		if( std::strcmp( type, PW_TYPE_INTERFACE_Node ) != 0 || !props )
		{
			return;
		}
		const char * cls = spa_dict_lookup( props, PW_KEY_MEDIA_CLASS );
		const char * name = spa_dict_lookup( props, PW_KEY_NODE_NAME );
		// Sources are recordable directly; sinks are recordable
		// via their monitor port (WirePlumber links the capture
		// stream to it when the sink is the target object).
		const bool isSource = cls && std::strcmp( cls, "Audio/Source" ) == 0;
		const bool isSink = cls && std::strcmp( cls, "Audio/Sink" ) == 0;
		if( ( !isSource && !isSink ) || !name )
		{
			return;
		}
		const char * desc = spa_dict_lookup( props, PW_KEY_NODE_DESCRIPTION );
		const char * nick = spa_dict_lookup( props, PW_KEY_NODE_NICK );
		auto * list = static_cast<QVector<InputDeviceInfo> *>( data );
		QString label = QString::fromUtf8( desc ? desc : ( nick ? nick : name ) );
		if( isSink )
		{
			label += QStringLiteral( " (monitor)" );
		}
		list->push_back( { QString::fromUtf8( name ), label, isSink } );
	};
	pw_registry_add_listener( registry, &registryListener, &regEvents, &devices );

	struct pw_core_events coreEvents = {};
	coreEvents.version = PW_VERSION_CORE_EVENTS;
	coreEvents.done =
		[]( void * data, uint32_t id, int seq )
	{
		auto * state = static_cast<SyncState *>( data );
		if( id == PW_ID_CORE && seq == state->seq )
		{
			state->done = true;
		}
	};
	pw_core_add_listener( core, &coreListener, &coreEvents, &syncState );
	// Wait specifically for OUR sync to complete: unrelated done
	// events (proxy creation etc.) arrive earlier and must not end
	// the wait before the registry globals have been delivered.
	syncState.seq = pw_core_sync( core, PW_ID_CORE, 0 );
	for( int i = 0; i < 150 && !syncState.done; ++i )
	{
		pw_loop_iterate( pw_main_loop_get_loop( loop ), 10 );
	}
	pw_proxy_destroy( reinterpret_cast<struct pw_proxy *>( registry ) );
	pw_core_disconnect( core );
	pw_context_destroy( context );
	pw_main_loop_destroy( loop );
	return devices;
}

} // anonymous namespace



AudioPipeWire::setupWidget::setupWidget( QWidget * _parent ) :
	AudioDeviceSetupWidget( AudioPipeWire::name(), _parent )
{
	QFormLayout * form = new QFormLayout( this );

	auto * label = new QLabel(
		tr( "Uses the default PipeWire output device selected by your "
			"session manager (media role: Music). Recording uses "
			"the input device selected below, or the session "
			"manager's default source (e.g. your microphone)." ), this );
	label->setWordWrap( true );
	form->addRow( label );

	m_inputBox = new QComboBox( this );
	m_inputBox->addItem( tr( "(System default)" ), QString() );
	for( const auto & device : queryInputDevices() )
	{
		// Sink selections are stored with a "sink:" prefix so the
		// capture stream knows to set stream.capture.sink (a plain
		// target.object on a sink is ignored by WirePlumber and
		// the stream falls back to the default source).
		m_inputBox->addItem( device.label,
			device.isSink ? QStringLiteral( "sink:" ) + device.name : device.name );
	}
	const int inputIdx = m_inputBox->findData(
		ConfigManager::inst()->value( "audioengine", "pipewireinput" ) );
	if( inputIdx >= 0 )
	{
		m_inputBox->setCurrentIndex( inputIdx );
	}
	form->addRow( tr( "Recording input device" ), m_inputBox );

	m_quantumBox = new QComboBox( this );
	for( int quantum : { 256, 512, 1024, 2048 } )
	{
		m_quantumBox->addItem( QString::number( quantum ), quantum );
	}
	m_quantumBox->setCurrentIndex( m_quantumBox->findData( pipeWireQuantum() ) );
	form->addRow( tr( "Quantum (frames)" ), m_quantumBox );
}




void AudioPipeWire::setupWidget::saveSettings()
{
	// PipeWire routing is handled by the session manager; only the
	// quantum and recording input device are ours to save.
	if( m_quantumBox )
	{
		ConfigManager::inst()->setValue( "audioengine",
			"pipewirequantum", m_quantumBox->currentData().toString() );
	}
	if( m_inputBox )
	{
		ConfigManager::inst()->setValue( "audioengine",
			"pipewireinput", m_inputBox->currentData().toString() );
	}
}

} // namespace lmms

#endif // LMMS_HAVE_PIPEWIRE
