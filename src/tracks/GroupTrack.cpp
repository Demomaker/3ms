/*
 * GroupTrack.cpp - implementation of GroupTrack class
 *
 * Copyright (c) 2026 3MS contributors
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
 */

#include "GroupTrack.h"

#include "GroupTrackView.h"

namespace lmms
{

GroupTrack::GroupTrack(TrackContainer* tc) :
	Track(Track::Type::Group, tc)
{
	setName(tr("Group"));
}



bool GroupTrack::play(const TimePos& start, const f_cnt_t frames,
				const f_cnt_t frameBase, int clipNum)
{
	Q_UNUSED(start)
	Q_UNUSED(frames)
	Q_UNUSED(frameBase)
	Q_UNUSED(clipNum)
	// Header/folder track: holds no clips and produces no audio.
	// Its mute/solo/collapse state is applied to its children.
	return false;
}



gui::TrackView* GroupTrack::createView(gui::TrackContainerView* tcv)
{
	return new gui::GroupTrackView(this, tcv);
}



Clip* GroupTrack::createClip(const TimePos& pos)
{
	Q_UNUSED(pos)
	// Groups never hold clips. Callers that paste onto a group
	// row must handle nullptr (see TrackContentWidget).
	return nullptr;
}



void GroupTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode)
{
	Q_UNUSED(doc)
	Q_UNUSED(parent)
	Q_UNUSED(presetMode)
}



void GroupTrack::loadTrackSpecificSettings(const QDomElement& element)
{
	Q_UNUSED(element)
}



} // namespace lmms
