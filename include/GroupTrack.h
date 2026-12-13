/*
 * GroupTrack.h - declaration of GroupTrack class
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

#ifndef LMMS_GROUP_TRACK_H
#define LMMS_GROUP_TRACK_H

#include "Track.h"

namespace lmms
{

class TrackContainer;

namespace gui
{

class GroupTrackView;

} // namespace gui


//! @brief Folder/group header track (upstream #735)
class LMMS_EXPORT GroupTrack : public Track
{
	Q_OBJECT
public:
	GroupTrack(TrackContainer* tc);
	~GroupTrack() override = default;

	bool play(const TimePos& start, const f_cnt_t frames,
				const f_cnt_t frameBase, int clipNum = -1) override;
	gui::TrackView* createView(gui::TrackContainerView* tcv) override;
	Clip* createClip(const TimePos& pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings(const QDomElement& element) override;

protected:
	inline QString nodeName() const override
	{
		return "grouptrack";
	}

private:
	friend class gui::GroupTrackView;
} ;



} // namespace lmms

#endif // LMMS_GROUP_TRACK_H
