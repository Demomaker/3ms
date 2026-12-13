/*
 * DelayLine.h - sample ring delay used for plugin delay compensation
 *
 * Copyright (c) 2026 3MS contributors
 *
 * This file is part of LMMS.
 *
 * LMMS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * LMMS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with the GNU Library General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#ifndef LMMS_DELAY_LINE_H
#define LMMS_DELAY_LINE_H

#include <cstddef>
#include <vector>

#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace lmms
{

//! Ring delay used for plugin delay compensation: output is input
//! delayed by `delay` samples. In-place safe (in == out allowed)
//! because each frame is copied to a local before its ring slot is
//! overwritten, and ring capacity exceeds delay + period size.
//! The ring grows (zeroed) on demand; `pos` is the write position.
inline void delayFrames( const SampleFrame * in, SampleFrame * out,
	f_cnt_t frames, std::vector<SampleFrame> & ring,
	std::size_t & pos, f_cnt_t delay )
{
	if( delay <= 0 )
	{
		return;
	}
	const std::size_t need = static_cast<std::size_t>( delay ) +
		static_cast<std::size_t>( frames ) + 16;
	if( ring.size() < need )
	{
		ring.assign( need, SampleFrame() );
		pos = 0;
	}
	const std::size_t cap = ring.size();
	for( f_cnt_t i = 0; i < frames; ++i )
	{
		const std::size_t r = ( pos + cap - static_cast<std::size_t>( delay ) ) % cap;
		const SampleFrame inFrame = in[i];
		out[i] = ring[r];
		ring[pos] = inFrame;
		pos = ( pos + 1 ) % cap;
	}
}

} // namespace lmms

#endif // LMMS_DELAY_LINE_H
