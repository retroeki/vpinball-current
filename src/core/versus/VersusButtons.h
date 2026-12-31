// license:GPLv3+

#pragma once

// true: the table's script does not get this button now. Test: tests/test-versus-buttons.cpp
//
// flipper: a flipper button, else one that starts a game or a ball. matchHolds: the match has not begun (VersusLink::HOLD).
// photosTaken: no more photos of this table are to come. photos: how many were begun; more than one only for a dark table.
// between: none is being taken at this moment. Once the match runs, the first photo is all that a player waits for.
inline bool VersusButtonWaits(const bool flipper, const bool matchHolds, const bool photosTaken, const int photos, const bool between)
{
   if (!flipper && matchHolds)
      return true;
   const bool firstTaken = photos > 1 || (photos == 1 && between);
   return !photosTaken && (matchHolds || !firstTaken);
}

// false: this photo is not used, as the flippers were not raised for it and an earlier one shows them up
inline bool VersusPhotoCounts(const bool somebodyPlays, const bool hasPhoto)
{
   return !somebodyPlays || !hasPhoto;
}
