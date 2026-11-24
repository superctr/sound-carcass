// The songs the playlist plays: Standard MIDI Files, and Recomposer songs (RCP, R36, G36, MCP), which scgui makes
// Standard MIDI Files as they are about to play.

const RECOMPOSER = ['rcp', 'r36', 'g36', 'mcp'];
const both = (list) => list.flatMap((x) => [x, x.toUpperCase()]).join(',');

// the file dialogs' filters for them
export const SONG_FILES = [['Songs', `mid,MID,midi,smf,${both(RECOMPOSER)}`], ['Standard MIDI Files', 'mid,MID,midi,smf'],
	['Recomposer songs', both(RECOMPOSER)]];

export const isRecomposer = (path) => RECOMPOSER.includes((/\.(\w+)$/.exec(path) || [])[1]?.toLowerCase());
