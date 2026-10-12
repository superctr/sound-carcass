/* scgui: the Sound Canvas on the desktop -- the front panel in a window,
 * a playlist beside it.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gtk/gtk.h>
#include "scemu.h"
#include "panel.h"
#include "machine.h"
#include "session.h"
#include "smf.h"
#include "midi_io.h"
#include "audio.h"
#include "roms.h"
#include "config.h"
#include "combos.h"
#include "controls.h"
#include "brush.h"
#include "git_version.h"

#define MIDI_PORTS_MAX 64
#define AUDIO_DEVICES_MAX 64
#define MIDI_SLOTS 9           /* MIDI IN A-D, MIDI OUT, Song A-D; C and D only on an SC-8850 on USB */
#define COMPUTER_POSITIONS 4   /* the rear switch: MIDI, PC-1, PC-2, Mac (USB on the SC-8850; MIDI, PC, Mac, USB on the SC-8820) */

typedef struct app
{
	machine_t *mc;
	panel_t *panel;
	int size, scale;           /* the window size setting (4 or 8) and the screen's scale factor */
	uint32_t *frame;
	GtkWidget *window, *area, *playlist_window, *list, *list_scroll;
	GtkWidget *settings_window, *notebook, *audio_label, *audio_drop, *rate_drop, *block_drop, *volume_scale;
	GtkWidget *system_label, *model_check[MACHINE_SYSTEMS], *computer_check[COMPUTER_POSITIONS], *cache_label;
	GtkWidget *size_drop, *swap_check, *dock_check, *skip_boot_check, *sensing_check;
	GtkWidget *logo_popover, *system_popover, *list_popover;
	int menu_index;            /* the song the right-click menu is on, or -1 */
	GSimpleAction *system_model_action;   /* the system menu's radio state */
	GSimpleAction *system_sb55_action;    /* and its SB-55 check */
	scgui_config_t cfg;
	char config_file[1024];
	guint config_timer;
	GMainLoop *loop;
	GPtrArray *songs;          /* char * paths */
	int current;               /* index in songs, or -1 */
	bool paused;
	controls_t ctl;            /* the panel under the pointer; the power switch's state is its */
	/* the Sound Brush: the SB-55's panel docked above the module's, driving the list and the player */
	brush_t brush;
	panel_t *brush_panel;
	uint32_t *brush_frame;
	GtkWidget *column;         /* the window's child: the Brush's panel over the module's when docked */
	GtkWidget *brush_area;
	GtkWidget *brush_window;   /* the Brush's own window, when not docked; NULL until wanted */
	bool brush_engaged;        /* its panel is shown: it runs the list; hidden, the list runs as it always did */
	int brush_pressed;         /* the element under the held left button, or -1 */
	int brush_opposite;        /* the other half of its pair, pressed with the right button meanwhile, or -1 */
	panel_set_t brush_queued, brush_held;   /* elements the right button queues for the next key, or holds down */
	double brush_x, brush_y;   /* the pointer over the Brush, in its window's pixels */
	int loaded_song;           /* the row the machine holds, or -1 */
	uint64_t seen_generation;
	machine_state_t state;
	double pointer_x, pointer_y;
	midi_port_info_t ports[MIDI_PORTS_MAX];
	int port_count;
	audio_device_info_t devices[AUDIO_DEVICES_MAX];
	int device_count;
	int audio_choice;              /* index into devices, or -1 for the default */
	int rate_choice;               /* index into output_rates */
	int block_choice;
	bool system_updating;          /* the radio group is being set from the machine */
	scemu_model_t shown_model;
	bool shown_standby;        /* the standby the title carries */
	GtkWidget *midi_drop[MIDI_SLOTS], *midi_label[MIDI_SLOTS];
	int midi_choice[MIDI_SLOTS];   /* index into ports, or -1 */
	GtkWidget *combo_popover;
	GtkWidget *more;               /* the revealer with the less-used settings */
	machine_reset_t reset;
	scemu_map_t map;
	int combo_ids[64];
	/* the ROM files window: the settings file's ROM keys, and how each system's set stands */
	GtkWidget *rom_window, *rom_path_entry, *rom_status[MACHINE_SYSTEMS], *rom_system_drop, *rom_start;
	GtkWidget *rom_entry[3], *rom_file_row[3][3];
	int rom_system;            /* the row whose own files are shown */
	bool rom_first;            /* opened because no machine could start: Start and Quit */
	bool rom_started;
	scplay_rom_source_t rom_source;
	char exe_dir[PATH_MAX];
	const char *cli_rom, *cli_model, *cli_files[3];   /* --rom, --model, --control, --internal, --wave */
} app_t;

static const char *const midi_slot_names[MIDI_SLOTS] = { "MIDI IN A", "MIDI IN B", "MIDI IN C", "MIDI IN D", "MIDI OUT",
                                                         "Song to A", "Song to B", "Song to C", "Song to D" };
static const bool midi_slot_is_input[MIDI_SLOTS] = { true, true, true, true, false, false, false, false, false };
/* the slots that are only there with four port groups */
static const bool midi_slot_is_extra[MIDI_SLOTS] = { false, false, true, true, false, false, false, true, true };

/* ---------------------------------------------------------------- options */

typedef struct options
{
	const char *model, *rom;
	const char *control, *internal, *wave;   /* --control, --wave: the model's own files, whatever their CRCs */
	scemu_map_t map;
	uint32_t midi_rate;
	bool active_sensing;
	int size;
	scemu_computer_switch_t computer[MACHINE_SYSTEMS];
	bool keep_settings, no_cache, no_audio, boot_animation;
	double tail;
	unsigned audio_rate;
} options_t;

/* what the output is asked of the device: 0 is the machine's own rate, the
 * words are --rate's and the settings file's, the labels the Settings tab's */
static const int output_rates[] = { 0, 32000, 44100, 48000 };
static const char *const output_rate_words[] = { "native", "32000", "44100", "48000" };
static const char *const output_rate_labels[] = { "the machine's own", "32000 Hz", "44100 Hz", "48000 Hz" };
#define RATE_CHOICES ((int)(sizeof(output_rates) / sizeof(output_rates[0])))

static int output_rate_index(const char *word)
{
	for (int n = 0; n < RATE_CHOICES; n++)
		if (!strcmp(output_rate_words[n], word))
			return n;
	return -1;
}

static void usage(FILE *fp)
{
	fprintf(fp,
	        "usage: scgui [options] [file.mid ...]\n"
	        "  --model NAME        sc88pro (default when its ROMs are found), sc88, sc88vl, sc8850,\n"
	        "                      sc8820, sc55mk2, sc55\n"
	        "  --rom PATH          a zip or directory with the ROM images\n"
	        "  --control FILE      the model's control ROM, whatever its CRC (needs --model)\n"
	        "  --internal FILE     the model's CPU ROM (SC-55, SC-55mkII, SC-8820, SC-8850),\n"
	        "                      whatever its CRC (needs --model)\n"
	        "  --wave FILE         the model's wave ROMs, descrambled and joined into one file,\n"
	        "                      whatever its CRC (needs --model)\n"
	        "  --map sc55|sc88|sc88pro|sc8850\n"
	        "                      play every part from that instrument map\n"
	        "  --midi-rate BAUD    31250 (default), 38400, 0\n"
	        "  --active-sensing    send active sensing (FE) out of the MIDI OUT\n"
	        "  --rate native|32000|44100|48000\n"
	        "                      the rate to ask the output device for; native (the default) is\n"
	        "                      the machine's own\n"
	        "  --size 4|8          the window size: 4 the small panel, 8 twice as large\n"
	        "  --keep-settings     keep the machine's settings memory across sessions\n"
	        "  --no-cache          boot the firmware every time\n"
	        "  --no-audio          run without a sound card\n"
	        "  --tail N            seconds after a song's last event (default 4)\n");
}

static int parse_options(int argc, char **argv, options_t *o, GPtrArray *songs)
{
	for (int n = 1; n < argc; n++)
	{
		const char *a = argv[n];
		if (!strcmp(a, "--help") || !strcmp(a, "-h"))
		{
			usage(stdout);
			return 0;
		}
		else if (!strcmp(a, "--model") && n + 1 < argc)
			o->model = argv[++n];
		else if (!strcmp(a, "--rom") && n + 1 < argc)
			o->rom = argv[++n];
		else if (!strcmp(a, "--control") && n + 1 < argc)
			o->control = argv[++n];
		else if (!strcmp(a, "--internal") && n + 1 < argc)
			o->internal = argv[++n];
		else if (!strcmp(a, "--wave") && n + 1 < argc)
			o->wave = argv[++n];
		else if (!strcmp(a, "--map") && n + 1 < argc)
		{
			const char *v = argv[++n];
			o->map = !strcmp(v, "sc55") ? SCEMU_MAP_SC55 : !strcmp(v, "sc88") ? SCEMU_MAP_SC88
			         : !strcmp(v, "sc88pro") ? SCEMU_MAP_SC88PRO : !strcmp(v, "sc8850") ? SCEMU_MAP_SC8850
			         : SCEMU_MAP_NATIVE;
		}
		else if (!strcmp(a, "--midi-rate") && n + 1 < argc)
			o->midi_rate = (uint32_t)atoi(argv[++n]);
		else if (!strcmp(a, "--active-sensing"))
			o->active_sensing = true;
		else if (!strcmp(a, "--rate") && n + 1 < argc)
		{
			int choice = output_rate_index(argv[++n]);
			if (choice < 0)
			{
				fprintf(stderr, "scgui: --rate takes native, 32000, 44100 or 48000\n");
				usage(stderr);
				return -1;
			}
			o->audio_rate = (unsigned)output_rates[choice];
		}
		else if (!strcmp(a, "--size") && n + 1 < argc)
			o->size = atoi(argv[++n]);
		else if (!strcmp(a, "--tail") && n + 1 < argc)
			o->tail = atof(argv[++n]);
		else if (!strcmp(a, "--keep-settings"))
			o->keep_settings = true;
		else if (!strcmp(a, "--no-cache"))
			o->no_cache = true;
		else if (!strcmp(a, "--no-audio"))
			o->no_audio = true;
		else if (a[0] == '-' && a[1])
		{
			fprintf(stderr, "scgui: unknown option %s\n", a);
			usage(stderr);
			return -1;
		}
		else
			g_ptr_array_add(songs, g_strdup(a));
	}
	if ((o->control || o->internal || o->wave) && !o->model)
	{
		fprintf(stderr, "scgui: --control, --internal and --wave need --model\n");
		return -1;
	}
	return 1;
}

/* ---------------------------------------------------------------- the settings file */

static const char *const reset_words[MACHINE_RESET_COUNT] = { "none", "gm", "gs", "gm2", "xg", "sc88-single", "sc88-double" };
static const char *const map_words[] = { "native", "sc55", "sc88", "sc88pro", "sc8850" };
#define MAP_WORDS ((int)(sizeof(map_words) / sizeof(map_words[0])))

static int word_index(const char *const *words, int count, const char *word, int fallback)
{
	for (int n = 0; n < count; n++)
		if (!strcmp(words[n], word))
			return n;
	return fallback;
}

/* the rear COMPUTER switch, as the settings file spells it and as the unit
 * prints it; the SC-8850's fourth position is the one the others call Mac,
 * and the SC-8820's four are MIDI, PC, Mac and USB */
static const char *const computer_words[COMPUTER_POSITIONS] = { "midi", "pc1", "pc2", "mac" };
static const char *const computer_labels[COMPUTER_POSITIONS] = { "MIDI", "PC-1", "PC-2", "Mac" };
static const char *const computer_labels_sc8820[COMPUTER_POSITIONS] = { "MIDI", "PC", "Mac", "USB" };

static bool usb_is_fourth(scemu_model_t model)
{
	return model == SCEMU_MODEL_SC8850 || model == SCEMU_MODEL_SC8820;
}

static scemu_computer_switch_t computer_position(const char *word)
{
	if (!strcmp(word, "usb"))
		return SCEMU_COMPUTER_MAC;
	return (scemu_computer_switch_t)word_index(computer_words, COMPUTER_POSITIONS, word, SCEMU_COMPUTER_MIDI);
}

static const char *computer_word(scemu_model_t model, scemu_computer_switch_t sw)
{
	return sw == SCEMU_COMPUTER_MAC && usb_is_fourth(model) ? "usb" : computer_words[sw];
}

/* the SC-55 has no COMPUTER switch */
static bool has_computer_switch(scemu_model_t model)
{
	return model != SCEMU_MODEL_SC55;
}

static const char *computer_label(scemu_model_t model, scemu_computer_switch_t sw)
{
	if (model == SCEMU_MODEL_SC8820)
		return computer_labels_sc8820[sw];
	return sw == SCEMU_COMPUTER_MAC && model == SCEMU_MODEL_SC8850 ? "USB" : computer_labels[sw];
}

/* the entry of a fixed set nearest the file's number */
static int nearest_index(const int *values, int count, int want)
{
	int best = 0;
	for (int n = 1; n < count; n++)
		if (abs(values[n] - want) < abs(values[best] - want))
			best = n;
	return best;
}

static void options_from_config(const scgui_config_t *c, options_t *o)
{
	memset(o, 0, sizeof(*o));
	o->model = c->model[0] ? c->model : NULL;
	o->rom = c->rom[0] ? c->rom : NULL;
	o->size = c->size;
	for (int n = 0; n < MACHINE_SYSTEMS; n++)
		o->computer[n] = computer_position(c->computer[n]);
	o->map = (scemu_map_t)word_index(map_words, MAP_WORDS, c->map, SCEMU_MAP_NATIVE);
	o->midi_rate = (uint32_t)c->midi_rate;
	o->active_sensing = c->active_sensing;
	o->audio_rate = (unsigned)c->audio_rate;
	o->keep_settings = c->keep_settings;
	o->boot_animation = c->boot_animation;
	o->tail = c->tail;
}

static gboolean config_flush(gpointer user)
{
	app_t *app = user;
	app->config_timer = 0;
	if (app->config_file[0])
		config_save(&app->cfg, app->config_file);
	return G_SOURCE_REMOVE;
}

/* a moment after the last change, so the knob does not write a file per step */
static void config_touch(app_t *app)
{
	if (!app->config_timer)
		app->config_timer = g_timeout_add(1000, config_flush, app);
}

/* ---------------------------------------------------------------- playlist */

static void play_index(app_t *app, int index);
static void set_title(app_t *app);
static gboolean macro_done(gpointer user);
static void panel_rebuild(app_t *app, panel_model_t model, int size);
static void menu_append(GMenu *menu, const char *label, const char *action, int parameter);
static void brush_show(app_t *app);
static void brush_toggle(app_t *app);
static void brush_place(app_t *app);
static void brush_resize(app_t *app);
static void brush_press(app_t *app, brush_key_t key);

/* the Brush's clock: milliseconds, monotonic */
static uint64_t now_ms(void)
{
	return (uint64_t)(g_get_monotonic_time() / 1000);
}

static const char *song_label(const char *path, char *buf, size_t size)
{
	snprintf(buf, size, "%s", session_base_name(path));
	return buf;
}

static void list_select(app_t *app, int index)
{
	if (!app->list)
		return;
	GtkListBoxRow *row = index >= 0 ? gtk_list_box_get_row_at_index(GTK_LIST_BOX(app->list), index) : NULL;
	gtk_list_box_select_row(GTK_LIST_BOX(app->list), row);
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer user)
{
	app_t *app = user;
	play_index(app, gtk_list_box_row_get_index(row));
}

/* the songs array holds the order the rows are in; both move together */
static void songs_move(app_t *app, int from, int to)
{
	if (from == to || from < 0 || to < 0 || from >= (int)app->songs->len || to >= (int)app->songs->len)
		return;
	g_ptr_array_insert(app->songs, to, g_ptr_array_steal_index(app->songs, from));
	if (app->loaded_song == from)
		app->loaded_song = to;
	else if (from < app->loaded_song && app->loaded_song <= to)
		app->loaded_song--;
	else if (to <= app->loaded_song && app->loaded_song < from)
		app->loaded_song++;
	if (app->brush_engaged)
	{
		brush_move(&app->brush, from, to);
		app->current = brush_song(&app->brush);
	}
	else if (app->current == from)
		app->current = to;
	else if (from < app->current && app->current <= to)
		app->current--;
	else if (to <= app->current && app->current < from)
		app->current++;
}

static void songs_remove(app_t *app, int index)
{
	if (index < 0 || index >= (int)app->songs->len)
		return;
	if (app->list)
	{
		GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(app->list), index);
		if (row)
			gtk_list_box_remove(GTK_LIST_BOX(app->list), GTK_WIDGET(row));
	}
	g_ptr_array_remove_index(app->songs, index);
	if (index == app->loaded_song)
	{
		machine_unload(app->mc);
		app->loaded_song = -1;
	}
	else if (index < app->loaded_song)
		app->loaded_song--;
	if (app->brush_engaged)
	{
		brush_remove(&app->brush, index, now_ms());
		app->current = brush_song(&app->brush);
	}
	else if (index == app->current)
		app->current = -1;
	else if (index < app->current)
		app->current--;
	list_select(app, app->current);
}

/* a row is dragged as itself: nothing leaves the process */
static GdkContentProvider *on_row_drag_prepare(GtkDragSource *source, double x, double y, gpointer user)
{
	return gdk_content_provider_new_typed(GTK_TYPE_LIST_BOX_ROW, user);
}

static void on_row_drag_begin(GtkDragSource *source, GdkDrag *drag, gpointer user)
{
	GdkPaintable *icon = gtk_widget_paintable_new(GTK_WIDGET(user));
	gtk_drag_source_set_icon(source, icon, 0, 0);
	g_object_unref(icon);
}

static GtkListBoxRow *target_row(GtkDropTarget *target)
{
	return GTK_LIST_BOX_ROW(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target)));
}

static GdkDragAction on_row_drag_enter(GtkDropTarget *target, double x, double y, gpointer user)
{
	app_t *app = user;
	gtk_list_box_drag_highlight_row(GTK_LIST_BOX(app->list), target_row(target));
	return GDK_ACTION_MOVE;
}

static void on_row_drag_leave(GtkDropTarget *target, gpointer user)
{
	app_t *app = user;
	gtk_list_box_drag_unhighlight_row(GTK_LIST_BOX(app->list));
}

static gboolean on_row_drop(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user)
{
	app_t *app = user;
	GtkWidget *row = GTK_WIDGET(target_row(target));
	GtkWidget *dragged = g_value_get_object(value);
	gtk_list_box_drag_unhighlight_row(GTK_LIST_BOX(app->list));
	if (!dragged || dragged == row)
		return FALSE;
	int from = gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(dragged));
	int to = gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(row));
	g_object_ref(dragged);
	gtk_list_box_remove(GTK_LIST_BOX(app->list), dragged);
	gtk_list_box_insert(GTK_LIST_BOX(app->list), dragged, to);
	g_object_unref(dragged);
	songs_move(app, from, to);
	list_select(app, app->current);
	return TRUE;
}

static void on_list_pressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer user);

static GtkWidget *list_row(app_t *app, const char *path)
{
	char buf[300];
	GtkWidget *label = gtk_label_new(song_label(path, buf, sizeof(buf)));
	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
	gtk_widget_set_margin_start(label, 8);
	gtk_widget_set_margin_end(label, 8);
	gtk_widget_set_margin_top(label, 4);
	gtk_widget_set_margin_bottom(label, 4);
	GtkWidget *row = gtk_list_box_row_new();
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
	gtk_widget_set_tooltip_text(row, path);

	GtkDragSource *source = gtk_drag_source_new();
	gtk_drag_source_set_actions(source, GDK_ACTION_MOVE);
	g_signal_connect(source, "prepare", G_CALLBACK(on_row_drag_prepare), row);
	g_signal_connect(source, "drag-begin", G_CALLBACK(on_row_drag_begin), row);
	gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(source));

	GtkDropTarget *target = gtk_drop_target_new(GTK_TYPE_LIST_BOX_ROW, GDK_ACTION_MOVE);
	g_signal_connect(target, "enter", G_CALLBACK(on_row_drag_enter), app);
	g_signal_connect(target, "leave", G_CALLBACK(on_row_drag_leave), app);
	g_signal_connect(target, "drop", G_CALLBACK(on_row_drop), app);
	gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(target));
	return row;
}

/* index < 0 appends */
static void songs_insert(app_t *app, int index, const char *path)
{
	if (index < 0 || index > (int)app->songs->len)
		index = (int)app->songs->len;
	g_ptr_array_insert(app->songs, index, g_strdup(path));
	if (app->list)
		gtk_list_box_insert(GTK_LIST_BOX(app->list), list_row(app, path), index);
	if (app->loaded_song >= index)
		app->loaded_song++;
	if (app->brush_engaged)
	{
		brush_insert(&app->brush, index);
		app->current = brush_song(&app->brush);
	}
	else if (app->current >= index)
		app->current++;
}

static void songs_add(app_t *app, const char *path)
{
	songs_insert(app, -1, path);
}

/* files dropped on the window land where the pointer is, or at the end */
static int drop_position(app_t *app, GtkWidget *from, double x, double y)
{
	graphene_point_t at;
	if (!gtk_widget_compute_point(from, app->list, &GRAPHENE_POINT_INIT((float)x, (float)y), &at))
		return -1;
	GtkListBoxRow *row = at.y >= 0 ? gtk_list_box_get_row_at_y(GTK_LIST_BOX(app->list), (int)at.y) : NULL;
	return row ? gtk_list_box_row_get_index(row) : -1;
}

static gboolean on_files_dropped(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user)
{
	app_t *app = user;
	if (!G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
		return FALSE;
	GSList *files = gdk_file_list_get_files(g_value_get_boxed(value));
	bool was_empty = app->songs->len == 0;
	GtkWidget *from = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
	int at = app->list && gtk_widget_is_ancestor(app->list, from) ? drop_position(app, from, x, y) : -1;
	for (GSList *l = files; l; l = l->next)
	{
		char *path = g_file_get_path(l->data);
		if (path && !g_file_test(path, G_FILE_TEST_IS_DIR))
		{
			songs_insert(app, at, path);
			if (at >= 0)
				at++;
		}
		g_free(path);
	}
	g_slist_free(files);
	if (!app->brush_engaged && was_empty && app->songs->len)
		play_index(app, 0);
	else
		list_select(app, app->current);
	return TRUE;
}

/* ---------------------------------------------------------------- the song menu */

static void on_song_folder(GSimpleAction *a, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	if (app->menu_index < 0 || app->menu_index >= (int)app->songs->len)
		return;
	GFile *file = g_file_new_for_path(g_ptr_array_index(app->songs, app->menu_index));
	GtkFileLauncher *launcher = gtk_file_launcher_new(file);
	gtk_file_launcher_open_containing_folder(launcher, GTK_WINDOW(app->playlist_window), NULL, NULL, NULL);
	g_object_unref(launcher);
	g_object_unref(file);
}

static void on_song_remove(GSimpleAction *a, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	songs_remove(app, app->menu_index);
	app->menu_index = -1;
}

static void song_menu(app_t *app)
{
	static const GActionEntry entries[] =
	{
		{ "folder", on_song_folder, NULL, NULL, NULL, { 0 } },
		{ "remove", on_song_remove, NULL, NULL, NULL, { 0 } },
	};
	GSimpleActionGroup *group = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), app);
	/* on the popover's own parent: action lookup only walks upward */
	gtk_widget_insert_action_group(app->list_scroll, "song", G_ACTION_GROUP(group));
	g_object_unref(group);

	GMenu *menu = g_menu_new();
	menu_append(menu, "Go to source directory", "song.folder", -1);
	menu_append(menu, "Remove file from playlist", "song.remove", -1);
	app->list_popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	g_object_unref(menu);
	/* on the scroll, not on the list: a popover among the rows is a child the
	   list box's own row walks trip over, gtk_list_box_remove_all() forever */
	gtk_widget_set_parent(app->list_popover, app->list_scroll);
	gtk_popover_set_has_arrow(GTK_POPOVER(app->list_popover), FALSE);

	GtkGesture *click = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
	g_signal_connect(click, "pressed", G_CALLBACK(on_list_pressed), app);
	gtk_widget_add_controller(app->list, GTK_EVENT_CONTROLLER(click));
}

static void on_list_pressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer user)
{
	app_t *app = user;
	GtkListBoxRow *row = y >= 0 ? gtk_list_box_get_row_at_y(GTK_LIST_BOX(app->list), (int)y) : NULL;
	if (!row)
		return;
	app->menu_index = gtk_list_box_row_get_index(row);
	gtk_list_box_select_row(GTK_LIST_BOX(app->list), row);
	graphene_point_t point;
	if (!gtk_widget_compute_point(app->list, app->list_scroll, &GRAPHENE_POINT_INIT((float)x, (float)y), &point))
		return;
	GdkRectangle at = { (int)point.x, (int)point.y, 1, 1 };
	gtk_popover_set_pointing_to(GTK_POPOVER(app->list_popover), &at);
	gtk_popover_popup(GTK_POPOVER(app->list_popover));
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void on_files_chosen(GObject *source, GAsyncResult *result, gpointer user)
{
	app_t *app = user;
	GListModel *files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), result, NULL);
	if (!files)
		return;
	bool was_empty = app->songs->len == 0;
	for (guint n = 0; n < g_list_model_get_n_items(files); n++)
	{
		GFile *f = g_list_model_get_item(files, n);
		char *path = g_file_get_path(f);
		if (path)
			songs_add(app, path);
		g_free(path);
		g_object_unref(f);
	}
	g_object_unref(files);
	if (!app->brush_engaged && was_empty && app->songs->len)
		play_index(app, 0);
	else
		list_select(app, app->current);
}

static void on_add_clicked(GtkButton *b, gpointer user)
{
	app_t *app = user;
	GtkFileDialog *dialog = gtk_file_dialog_new();
	gtk_file_dialog_set_title(dialog, "Add Standard MIDI Files");
	GtkFileFilter *filter = gtk_file_filter_new();
	gtk_file_filter_set_name(filter, "Standard MIDI Files");
	gtk_file_filter_add_pattern(filter, "*.mid");
	gtk_file_filter_add_pattern(filter, "*.MID");
	gtk_file_filter_add_pattern(filter, "*.midi");
	GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
	g_list_store_append(filters, filter);
	gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
	GtkWindow *parent = GTK_WINDOW(app->playlist_window ? app->playlist_window : app->window);
	gtk_file_dialog_open_multiple(dialog, parent, NULL, on_files_chosen, app);
	g_object_unref(filters);
	g_object_unref(filter);
	g_object_unref(dialog);
}

/* The toolbar and the keys: while the Brush's window is open they are its keys (the list is its
 * disk); otherwise the list runs as it always did, straight to the machine. */
static void on_prev_clicked(GtkButton *b, gpointer user)
{
	app_t *app = user;
	if (app->brush_engaged)
		brush_press(app, BRUSH_KEY_SONG_LEFT);
	else if (app->current > 0)
		play_index(app, app->current - 1);
}

static void on_next_clicked(GtkButton *b, gpointer user)
{
	app_t *app = user;
	if (app->brush_engaged)
		brush_press(app, BRUSH_KEY_SONG_RIGHT);
	else if (app->current + 1 < (int)app->songs->len)
		play_index(app, app->current + 1);
}

/* on the Brush, PAUSE while a song plays and PLAY when nothing does, since PAUSE means nothing to
 * the SB-55 then */
static void on_pause_clicked(GtkButton *b, gpointer user)
{
	app_t *app = user;
	if (app->brush_engaged)
		brush_press(app, brush_playing(&app->brush) ? BRUSH_KEY_PAUSE : BRUSH_KEY_PLAY);
	else
	{
		app->paused = !app->paused;
		machine_pause(app->mc, app->paused);
	}
}

static void on_stop_clicked(GtkButton *b, gpointer user)
{
	app_t *app = user;
	if (app->brush_engaged)
		brush_press(app, BRUSH_KEY_STOP);
	else
	{
		machine_unload(app->mc);
		app->loaded_song = -1;
		app->current = -1;
		list_select(app, -1);
	}
}

/* the list emptied: the disk taken out of the Brush */
static void songs_clear(app_t *app)
{
	machine_unload(app->mc);
	app->loaded_song = -1;
	app->current = -1;
	g_ptr_array_set_size(app->songs, 0);
	if (app->list)
		gtk_list_box_remove_all(GTK_LIST_BOX(app->list));
	if (app->brush_engaged)
		brush_set_disk(&app->brush, 0, now_ms());
}

static void on_clear_clicked(GtkButton *b, gpointer user)
{
	songs_clear(user);
}

static gboolean on_playlist_close(GtkWindow *w, gpointer user)
{
	app_t *app = user;
	gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
	(void)app;
	return TRUE;
}

/* ---------------------------------------------------------------- MIDI ports */

static void midi_apply(app_t *app, int slot)
{
	int choice = app->midi_choice[slot];
	if (midi_slot_is_input[slot])
		machine_midi_input(app->mc, slot, choice >= 0 ? app->ports[choice].in_id : -1);
	else
		machine_midi_output(app->mc, slot - MIDI_IO_INPUT_COUNT, choice >= 0 ? app->ports[choice].out_id : -1);
	snprintf(app->cfg.midi[slot], sizeof(app->cfg.midi[slot]), "%s", choice >= 0 ? app->ports[choice].name : "");
	config_touch(app);
}

static void on_midi_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	int slot = GPOINTER_TO_INT(g_object_get_data(drop, "slot"));
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	int choice = -1;
	if (sel != GTK_INVALID_LIST_POSITION && sel > 0)
	{
		/* the list holds "none" then the ports that fit the slot, in order */
		guint seen = 0;
		for (int n = 0; n < app->port_count; n++)
		{
			bool fits = midi_slot_is_input[slot] ? app->ports[n].readable : app->ports[n].writable;
			if (fits && ++seen == sel)
			{
				choice = n;
				break;
			}
		}
	}
	if (choice != app->midi_choice[slot])
	{
		app->midi_choice[slot] = choice;
		midi_apply(app, slot);
	}
}

static void midi_fill(app_t *app)
{
	app->port_count = machine_midi_list(app->mc, app->ports, MIDI_PORTS_MAX);
	for (int slot = 0; slot < MIDI_SLOTS; slot++)
	{
		GtkStringList *list = gtk_string_list_new(NULL);
		gtk_string_list_append(list, "none");
		guint selected = 0, seen = 0;
		for (int n = 0; n < app->port_count; n++)
		{
			bool fits = midi_slot_is_input[slot] ? app->ports[n].readable : app->ports[n].writable;
			if (!fits)
				continue;
			gtk_string_list_append(list, app->ports[n].name);
			seen++;
			if (n == app->midi_choice[slot])
				selected = seen;
		}
		g_signal_handlers_block_by_func(app->midi_drop[slot], on_midi_selected, app);
		gtk_drop_down_set_model(GTK_DROP_DOWN(app->midi_drop[slot]), G_LIST_MODEL(list));
		gtk_drop_down_set_selected(GTK_DROP_DOWN(app->midi_drop[slot]), selected);
		g_signal_handlers_unblock_by_func(app->midi_drop[slot], on_midi_selected, app);
		g_object_unref(list);
	}
}

/* the rows for port groups C and D come and go with the machine that has them */
static void midi_rows_show(app_t *app)
{
	bool four = machine_midi_ports(app->mc) == 4;
	for (int slot = 0; slot < MIDI_SLOTS; slot++)
	{
		if (!app->midi_label[slot])
			continue;
		gtk_widget_set_visible(app->midi_label[slot], four || !midi_slot_is_extra[slot]);
		gtk_widget_set_visible(app->midi_drop[slot], four || !midi_slot_is_extra[slot]);
	}
}

static void on_midi_refresh(GtkButton *b, gpointer user)
{
	app_t *app = user;
	/* a port that is gone drops to none; the rest keep their choice by name */
	midi_port_info_t old[MIDI_PORTS_MAX];
	int old_choice[MIDI_SLOTS];
	memcpy(old, app->ports, sizeof(old));
	memcpy(old_choice, app->midi_choice, sizeof(old_choice));
	machine_midi_rescan(app->mc);
	int count = machine_midi_list(app->mc, app->ports, MIDI_PORTS_MAX);
	for (int slot = 0; slot < MIDI_SLOTS; slot++)
	{
		app->midi_choice[slot] = -1;
		if (old_choice[slot] < 0)
			continue;
		for (int n = 0; n < count; n++)
			if (strcmp(app->ports[n].name, old[old_choice[slot]].name) == 0)
				app->midi_choice[slot] = n;
		if (app->midi_choice[slot] != old_choice[slot])
			midi_apply(app, slot);
	}
	midi_fill(app);
}

static void on_reset_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	if (sel < MACHINE_RESET_COUNT)
	{
		app->reset = (machine_reset_t)sel;
		machine_set_reset(app->mc, app->reset);
		snprintf(app->cfg.reset, sizeof(app->cfg.reset), "%s", reset_words[app->reset]);
		config_touch(app);
	}
}

static void on_map_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	if (sel <= SCEMU_MAP_SC8850)
	{
		app->map = (scemu_map_t)sel;
		machine_set_map(app->mc, app->map);
		snprintf(app->cfg.map, sizeof(app->cfg.map), "%s", map_words[app->map]);
		config_touch(app);
	}
}

static GtkWidget *settings_grid(void)
{
	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
	gtk_widget_set_margin_start(grid, 8);
	gtk_widget_set_margin_end(grid, 8);
	gtk_widget_set_margin_top(grid, 8);
	gtk_widget_set_margin_bottom(grid, 8);
	return grid;
}

static GtkWidget *grid_row(GtkWidget *grid, int row, const char *name, GtkWidget *widget)
{
	GtkWidget *label = gtk_label_new(name);
	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
	gtk_widget_set_hexpand(widget, TRUE);
	gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
	return label;
}

static GtkWidget *midi_drop(app_t *app, int slot)
{
	app->midi_drop[slot] = gtk_drop_down_new(NULL, NULL);
	g_object_set_data(G_OBJECT(app->midi_drop[slot]), "slot", GINT_TO_POINTER(slot));
	g_signal_connect(app->midi_drop[slot], "notify::selected", G_CALLBACK(on_midi_selected), app);
	return app->midi_drop[slot];
}

/* the ports a user looks for first, always in view */
static GtkWidget *midi_section(app_t *app)
{
	GtkWidget *grid = settings_grid();
	for (int slot = 0; slot <= MIDI_IO_INPUT_COUNT; slot++)
		app->midi_label[slot] = grid_row(grid, slot, midi_slot_names[slot], midi_drop(app, slot));
	GtkWidget *refresh = gtk_button_new_from_icon_name("view-refresh-symbolic");
	gtk_widget_set_tooltip_text(refresh, "Look for ports again");
	gtk_widget_set_valign(refresh, GTK_ALIGN_START);
	g_signal_connect(refresh, "clicked", G_CALLBACK(on_midi_refresh), app);
	gtk_grid_attach(GTK_GRID(grid), refresh, 2, 0, 1, 1);
	return grid;
}

/* the rest, behind the toolbar's toggle */
static GtkWidget *more_section(app_t *app)
{
	GtkWidget *grid = settings_grid();
	const int first = MIDI_IO_INPUT_COUNT + 1;
	for (int slot = first; slot < MIDI_SLOTS; slot++)
		app->midi_label[slot] = grid_row(grid, slot - first, midi_slot_names[slot], midi_drop(app, slot));

	GtkStringList *resets = gtk_string_list_new(machine_reset_names);
	GtkWidget *reset = gtk_drop_down_new(G_LIST_MODEL(resets), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(reset), app->reset);
	g_signal_connect(reset, "notify::selected", G_CALLBACK(on_reset_selected), app);
	grid_row(grid, MIDI_IO_OUTPUT_COUNT - 1, "Before each song", reset);

	static const char *const map_names[] = { "as the song selects", "SC-55 map", "SC-88 map", "SC-88Pro map", "SC-8850 map", NULL };
	GtkStringList *maps = gtk_string_list_new(map_names);
	GtkWidget *map = gtk_drop_down_new(G_LIST_MODEL(maps), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(map), app->map);
	g_signal_connect(map, "notify::selected", G_CALLBACK(on_map_selected), app);
	grid_row(grid, MIDI_IO_OUTPUT_COUNT, "Instrument map", map);

	app->more = gtk_revealer_new();
	gtk_revealer_set_child(GTK_REVEALER(app->more), grid);
	gtk_revealer_set_reveal_child(GTK_REVEALER(app->more), FALSE);
	return app->more;
}

static void on_more_toggled(GtkToggleButton *b, gpointer user)
{
	app_t *app = user;
	gtk_revealer_set_reveal_child(GTK_REVEALER(app->more), gtk_toggle_button_get_active(b));
}

static GtkWidget *toolbar_button(const char *icon, const char *tip, GCallback cb, app_t *app)
{
	GtkWidget *b = gtk_button_new_from_icon_name(icon);
	gtk_widget_set_tooltip_text(b, tip);
	g_signal_connect(b, "clicked", cb, app);
	return b;
}

static void playlist_show(app_t *app)
{
	if (!app->playlist_window)
	{
		GtkWidget *w = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(w), "Playlist");
		gtk_window_set_default_size(GTK_WINDOW(w), 420, 480);
		gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(app->window));
		gtk_window_set_hide_on_close(GTK_WINDOW(w), TRUE);
		g_signal_connect(w, "close-request", G_CALLBACK(on_playlist_close), app);

		GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		gtk_widget_set_margin_start(bar, 6);
		gtk_widget_set_margin_end(bar, 6);
		gtk_widget_set_margin_top(bar, 6);
		gtk_widget_set_margin_bottom(bar, 6);
		gtk_box_append(GTK_BOX(bar), toolbar_button("list-add-symbolic", "Add files", G_CALLBACK(on_add_clicked), app));
		gtk_box_append(GTK_BOX(bar), toolbar_button("media-skip-backward-symbolic", "Previous", G_CALLBACK(on_prev_clicked), app));
		gtk_box_append(GTK_BOX(bar), toolbar_button("media-playback-pause-symbolic", "Pause / resume", G_CALLBACK(on_pause_clicked), app));
		gtk_box_append(GTK_BOX(bar), toolbar_button("media-playback-stop-symbolic", "Stop", G_CALLBACK(on_stop_clicked), app));
		gtk_box_append(GTK_BOX(bar), toolbar_button("media-skip-forward-symbolic", "Next", G_CALLBACK(on_next_clicked), app));
		GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_widget_set_hexpand(spacer, TRUE);
		gtk_box_append(GTK_BOX(bar), spacer);
		gtk_box_append(GTK_BOX(bar), toolbar_button("edit-clear-all-symbolic", "Clear the list", G_CALLBACK(on_clear_clicked), app));
		GtkWidget *more = gtk_toggle_button_new();
		gtk_button_set_icon_name(GTK_BUTTON(more), "emblem-system-symbolic");
		gtk_widget_set_tooltip_text(more, "More settings: the song's own outputs, the reset before each song, the instrument map");
		g_signal_connect(more, "toggled", G_CALLBACK(on_more_toggled), app);
		gtk_box_append(GTK_BOX(bar), more);
		gtk_box_append(GTK_BOX(box), bar);

		app->list = gtk_list_box_new();
		gtk_list_box_set_selection_mode(GTK_LIST_BOX(app->list), GTK_SELECTION_SINGLE);
		g_signal_connect(app->list, "row-activated", G_CALLBACK(on_row_activated), app);
		for (guint n = 0; n < app->songs->len; n++)
			gtk_list_box_append(GTK_LIST_BOX(app->list), list_row(app, g_ptr_array_index(app->songs, n)));
		list_select(app, app->current);
		GtkWidget *scroll = gtk_scrolled_window_new();
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), app->list);
		gtk_widget_set_vexpand(scroll, TRUE);
		app->list_scroll = scroll;
		song_menu(app);
		gtk_box_append(GTK_BOX(box), scroll);
		gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
		gtk_box_append(GTK_BOX(box), midi_section(app));
		gtk_box_append(GTK_BOX(box), more_section(app));
		midi_fill(app);
		midi_rows_show(app);
		GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
		g_signal_connect(drop, "drop", G_CALLBACK(on_files_dropped), app);
		gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(drop));
		gtk_window_set_child(GTK_WINDOW(w), box);
		app->playlist_window = w;
	}
	gtk_window_present(GTK_WINDOW(app->playlist_window));
}

static void play_index(app_t *app, int index)
{
	if (index < 0 || index >= (int)app->songs->len)
		return;
	if (app->brush_engaged)
	{
		brush_select(&app->brush, index, true, now_ms());
		app->current = brush_song(&app->brush);
	}
	else
	{
		app->current = index;
		app->loaded_song = index;
		app->paused = false;
		machine_play(app->mc, g_ptr_array_index(app->songs, index));
	}
	list_select(app, app->current);
}

/* ---------------------------------------------------------------- audio settings */

static const int block_sizes[] = { 64, 128, 256, 512, 1024 };
#define BLOCK_CHOICES ((int)(sizeof(block_sizes) / sizeof(block_sizes[0])))

static void audio_readout(app_t *app)
{
	if (!app->audio_label)
		return;
	char text[384];
	snprintf(text, sizeof(text), "Output: %s\nLatency: %.0f ms from the machine to the jack\nUnderruns so far: %u",
	         app->state.audio, app->state.latency * 1000, app->state.underruns);
	gtk_label_set_text(GTK_LABEL(app->audio_label), text);
}

static void audio_apply(app_t *app)
{
	int device = app->audio_choice >= 0 ? app->devices[app->audio_choice].index : -1;
	machine_set_audio(app->mc, device, (unsigned)block_sizes[app->block_choice],
	                  (unsigned)output_rates[app->rate_choice]);
	snprintf(app->cfg.audio_device, sizeof(app->cfg.audio_device), "%s",
	         app->audio_choice >= 0 ? app->devices[app->audio_choice].name : "");
	app->cfg.audio_rate = output_rates[app->rate_choice];
	app->cfg.audio_block = block_sizes[app->block_choice];
	config_touch(app);
}

static void on_audio_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	int choice = sel == GTK_INVALID_LIST_POSITION || sel == 0 ? -1 : (int)sel - 1;
	if (choice != app->audio_choice)
	{
		app->audio_choice = choice;
		audio_apply(app);
	}
}

static void on_rate_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	if (sel < (guint)RATE_CHOICES && (int)sel != app->rate_choice)
	{
		app->rate_choice = (int)sel;
		audio_apply(app);
	}
}

static void on_block_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	if (sel < (guint)BLOCK_CHOICES && (int)sel != app->block_choice)
	{
		app->block_choice = (int)sel;
		audio_apply(app);
	}
}

/* the list holds "default" then every output device; a choice survives by name */
static void audio_fill(app_t *app)
{
	char chosen[128] = "";
	if (app->audio_choice >= 0)
		snprintf(chosen, sizeof(chosen), "%s", app->devices[app->audio_choice].name);
	app->device_count = audio_list(app->devices, AUDIO_DEVICES_MAX);
	GtkStringList *list = gtk_string_list_new(NULL);
	gtk_string_list_append(list, "default");
	guint selected = 0;
	app->audio_choice = -1;
	for (int n = 0; n < app->device_count; n++)
	{
		gtk_string_list_append(list, app->devices[n].name);
		if (chosen[0] && strcmp(chosen, app->devices[n].name) == 0)
		{
			app->audio_choice = n;
			selected = (guint)n + 1;
		}
	}
	g_signal_handlers_block_by_func(app->audio_drop, on_audio_selected, app);
	gtk_drop_down_set_model(GTK_DROP_DOWN(app->audio_drop), G_LIST_MODEL(list));
	gtk_drop_down_set_selected(GTK_DROP_DOWN(app->audio_drop), selected);
	g_signal_handlers_unblock_by_func(app->audio_drop, on_audio_selected, app);
	g_object_unref(list);
}

static void on_audio_refresh(GtkButton *b, gpointer user)
{
	app_t *app = user;
	bool had = app->audio_choice >= 0;
	audio_fill(app);
	if (had && app->audio_choice < 0)
		audio_apply(app);
}

static void on_volume_changed(GtkRange *range, gpointer user)
{
	app_t *app = user;
	float turn = (float)(gtk_range_get_value(range) / 100);
	if (turn == app->ctl.knob)
		return;
	controls_set_knob(&app->ctl, turn);
	machine_set_gain(app->mc, app->ctl.knob * app->ctl.knob);
	app->cfg.volume = app->ctl.knob;
	config_touch(app);
}

/* the knob turned on the panel: the slider follows without answering back */
static void volume_readout(app_t *app)
{
	if (!app->volume_scale)
		return;
	g_signal_handlers_block_by_func(app->volume_scale, on_volume_changed, app);
	gtk_range_set_value(GTK_RANGE(app->volume_scale), app->ctl.knob * 100);
	g_signal_handlers_unblock_by_func(app->volume_scale, on_volume_changed, app);
}

static GtkWidget *audio_page(app_t *app)
{
	GtkWidget *grid = settings_grid();
	app->audio_drop = gtk_drop_down_new(NULL, NULL);
	g_signal_connect(app->audio_drop, "notify::selected", G_CALLBACK(on_audio_selected), app);
	grid_row(grid, 0, "Output device", app->audio_drop);
	GtkWidget *refresh = gtk_button_new_from_icon_name("view-refresh-symbolic");
	gtk_widget_set_tooltip_text(refresh, "Look for devices again");
	g_signal_connect(refresh, "clicked", G_CALLBACK(on_audio_refresh), app);
	gtk_grid_attach(GTK_GRID(grid), refresh, 2, 0, 1, 1);

	GtkStringList *rates = gtk_string_list_new(NULL);
	for (int n = 0; n < RATE_CHOICES; n++)
		gtk_string_list_append(rates, output_rate_labels[n]);
	app->rate_drop = gtk_drop_down_new(G_LIST_MODEL(rates), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(app->rate_drop), app->rate_choice);
	gtk_widget_set_tooltip_text(app->rate_drop, "The rate the device is asked for; the machine's output is"
	                                            " converted to whatever it opens at");
	g_signal_connect(app->rate_drop, "notify::selected", G_CALLBACK(on_rate_selected), app);
	grid_row(grid, 1, "Output rate", app->rate_drop);

	GtkStringList *blocks = gtk_string_list_new(NULL);
	for (int n = 0; n < BLOCK_CHOICES; n++)
	{
		char text[64];
		snprintf(text, sizeof(text), "%d frames, %.0f ms", block_sizes[n], block_sizes[n] * 1000.0 / 32000);
		gtk_string_list_append(blocks, text);
	}
	app->block_drop = gtk_drop_down_new(G_LIST_MODEL(blocks), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(app->block_drop), app->block_choice);
	g_signal_connect(app->block_drop, "notify::selected", G_CALLBACK(on_block_selected), app);
	grid_row(grid, 2, "Buffer", app->block_drop);

	app->volume_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
	gtk_scale_set_draw_value(GTK_SCALE(app->volume_scale), TRUE);
	gtk_scale_set_value_pos(GTK_SCALE(app->volume_scale), GTK_POS_RIGHT);
	gtk_scale_set_digits(GTK_SCALE(app->volume_scale), 0);
	gtk_range_set_value(GTK_RANGE(app->volume_scale), app->ctl.knob * 100);
	gtk_widget_set_tooltip_text(app->volume_scale, "The volume knob, the program's output gain; it turns"
	                                               " with the scroll wheel over the panel too");
	g_signal_connect(app->volume_scale, "value-changed", G_CALLBACK(on_volume_changed), app);
	grid_row(grid, 3, "Volume", app->volume_scale);

	app->audio_label = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(app->audio_label), 0);
	gtk_widget_set_margin_top(app->audio_label, 8);
	gtk_grid_attach(GTK_GRID(grid), app->audio_label, 0, 4, 3, 1);
	audio_fill(app);
	audio_readout(app);
	return grid;
}

/* ---------------------------------------------------------------- the interface */

#define SIZE_SMALL 4
#define SIZE_LARGE 8

static void on_size_selected(GObject *drop, GParamSpec *spec, gpointer user)
{
	app_t *app = user;
	(void)spec;
	int size = gtk_drop_down_get_selected(GTK_DROP_DOWN(drop)) ? SIZE_LARGE : SIZE_SMALL;
	if (size == app->size)
		return;
	app->cfg.size = size;
	panel_rebuild(app, panel_model(app->panel), size);
	config_touch(app);
}

static void on_swap_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	bool swap = gtk_check_button_get_active(b);
	if (swap == app->cfg.swap_buttons)
		return;
	app->cfg.swap_buttons = swap;
	controls_set_swap_buttons(&app->ctl, swap);
	config_touch(app);
}

static void on_dock_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	bool dock = gtk_check_button_get_active(b);
	if (dock == app->cfg.sb55_dock)
		return;
	app->cfg.sb55_dock = dock;
	if (app->brush_engaged)
		brush_place(app);
	config_touch(app);
}

static GtkWidget *interface_page(app_t *app)
{
	GtkWidget *grid = settings_grid();
	GtkStringList *sizes = gtk_string_list_new(NULL);
	gtk_string_list_append(sizes, "Small");
	gtk_string_list_append(sizes, "Large, twice the size");
	app->size_drop = gtk_drop_down_new(G_LIST_MODEL(sizes), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(app->size_drop), app->size >= SIZE_LARGE ? 1 : 0);
	gtk_widget_set_tooltip_text(app->size_drop, "The panel is drawn from artwork baked at two sizes;"
	                                            " the window follows at once");
	g_signal_connect(app->size_drop, "notify::selected", G_CALLBACK(on_size_selected), app);
	grid_row(grid, 0, "Panel size", app->size_drop);

	GtkWidget *swap_label = gtk_label_new("Swap the right and middle mouse buttons: the combination menu"
	                                      " opens on a right-click and the queue-and-hold gesture moves to"
	                                      " the middle button.  The right button still presses the other"
	                                      " half of a pair.");
	gtk_label_set_xalign(GTK_LABEL(swap_label), 0);
	gtk_label_set_wrap(GTK_LABEL(swap_label), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(swap_label), 52);
	app->swap_check = gtk_check_button_new();
	gtk_check_button_set_child(GTK_CHECK_BUTTON(app->swap_check), swap_label);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(app->swap_check), app->cfg.swap_buttons);
	g_signal_connect(app->swap_check, "toggled", G_CALLBACK(on_swap_toggled), app);
	gtk_grid_attach(GTK_GRID(grid), app->swap_check, 0, 1, 3, 1);

	GtkWidget *dock_label = gtk_label_new("Dock the Sound Brush above the module's panel, in this window,"
	                                      " so the two stack and move together.  Off, it gets a window of"
	                                      " its own.");
	gtk_label_set_xalign(GTK_LABEL(dock_label), 0);
	gtk_label_set_wrap(GTK_LABEL(dock_label), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(dock_label), 52);
	app->dock_check = gtk_check_button_new();
	gtk_check_button_set_child(GTK_CHECK_BUTTON(app->dock_check), dock_label);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(app->dock_check), app->cfg.sb55_dock);
	g_signal_connect(app->dock_check, "toggled", G_CALLBACK(on_dock_toggled), app);
	gtk_grid_attach(GTK_GRID(grid), app->dock_check, 0, 2, 3, 1);
	return grid;
}

/* ---------------------------------------------------------------- system settings */

static void on_rom_files_clicked(GtkButton *button, gpointer user);

static void system_readout(app_t *app)
{
	if (!app->system_label)
		return;
	machine_rom_info_t info;
	machine_rom_info(app->mc, &info);
	char text[900];
	size_t at = (size_t)snprintf(text, sizeof(text), "Running: %s, control ROM %s\nROMs: %s",
	                             info.label, info.version[0] ? info.version : "unknown", info.origin);
	if (app->state.error[0] && at < sizeof(text))
		snprintf(text + at, sizeof(text) - at, "\n%s", app->state.error);
	gtk_label_set_text(GTK_LABEL(app->system_label), text);
	app->system_updating = true;
	const unsigned have = machine_models_available(app->mc);
	for (int n = 0; n < MACHINE_SYSTEMS; n++)
	{
		const bool there = (have >> machine_systems[n]) & 1;
		gtk_widget_set_sensitive(app->model_check[n], there);
		gtk_widget_set_tooltip_text(app->model_check[n], there ? NULL : "ROM images not found");
		if (machine_systems[n] == info.model)
			gtk_check_button_set_active(GTK_CHECK_BUTTON(app->model_check[n]), TRUE);
	}
	int row = machine_system_index(info.model);
	scemu_computer_switch_t sw = row < 0 ? SCEMU_COMPUTER_MIDI : computer_position(app->cfg.computer[row]);
	for (int n = 0; n < COMPUTER_POSITIONS; n++)
	{
		gtk_check_button_set_label(GTK_CHECK_BUTTON(app->computer_check[n]),
		                           computer_label(info.model, (scemu_computer_switch_t)n));
		gtk_widget_set_sensitive(app->computer_check[n], has_computer_switch(info.model));
		if (n == (int)sw)
			gtk_check_button_set_active(GTK_CHECK_BUTTON(app->computer_check[n]), TRUE);
	}
	app->system_updating = false;
	midi_rows_show(app);
}

static void on_model_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	if (app->system_updating || !gtk_check_button_get_active(b))
		return;
	scemu_model_t model = (scemu_model_t)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "model"));
	if (model == machine_model(app->mc))
		return;
	machine_set_model(app->mc, model);
	snprintf(app->cfg.model, sizeof(app->cfg.model), "%s", scplay_model_name(model));
	config_touch(app);
}

static void on_computer_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	if (app->system_updating || !gtk_check_button_get_active(b))
		return;
	scemu_computer_switch_t sw = (scemu_computer_switch_t)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "position"));
	scemu_model_t model = machine_model(app->mc);
	int row = machine_system_index(model);
	if (row < 0 || sw == computer_position(app->cfg.computer[row]))
		return;
	snprintf(app->cfg.computer[row], sizeof(app->cfg.computer[row]), "%s", computer_word(model, sw));
	config_touch(app);
	machine_set_computer_switch(app->mc, sw);
}

/* the box is the other way round: the machine starts at once unless it is cleared */
static void on_skip_boot_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	bool animate = !gtk_check_button_get_active(b);
	if (animate == app->cfg.boot_animation)
		return;
	app->cfg.boot_animation = animate;
	machine_set_boot_animation(app->mc, animate);
	config_touch(app);
}

static void on_sensing_toggled(GtkCheckButton *b, gpointer user)
{
	app_t *app = user;
	bool on = gtk_check_button_get_active(b);
	if (on == app->cfg.active_sensing)
		return;
	app->cfg.active_sensing = on;
	machine_set_active_sensing(app->mc, on);
	config_touch(app);
}

static void on_clear_cache(GtkButton *button, gpointer user)
{
	app_t *app = user;
	(void)button;
	int gone = session_clear_cache();
	char text[80];
	if (gone < 0)
		snprintf(text, sizeof(text), "No cache to clear");
	else
		snprintf(text, sizeof(text), gone == 1 ? "%d file cleared" : "%d files cleared", gone);
	gtk_label_set_text(GTK_LABEL(app->cache_label), text);
}

static GtkWidget *system_page(app_t *app)
{
	GtkWidget *grid = settings_grid();
	scemu_model_t model = machine_model(app->mc);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	app->system_updating = true;
	for (int n = 0; n < MACHINE_SYSTEMS; n++)
	{
		GtkWidget *b = gtk_check_button_new_with_label(scplay_model_label(machine_systems[n]));
		app->model_check[n] = b;
		if (n)
			gtk_check_button_set_group(GTK_CHECK_BUTTON(b), GTK_CHECK_BUTTON(app->model_check[0]));
		if (machine_systems[n] == model)
			gtk_check_button_set_active(GTK_CHECK_BUTTON(b), TRUE);
		g_object_set_data(G_OBJECT(b), "model", GINT_TO_POINTER((int)machine_systems[n]));
		g_signal_connect(b, "toggled", G_CALLBACK(on_model_toggled), app);
		gtk_box_append(GTK_BOX(box), b);
	}
	app->system_updating = false;
	grid_row(grid, 0, "System", box);

	GtkWidget *positions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	app->system_updating = true;
	for (int n = 0; n < COMPUTER_POSITIONS; n++)
	{
		GtkWidget *b = gtk_check_button_new_with_label(computer_label(model, (scemu_computer_switch_t)n));
		app->computer_check[n] = b;
		gtk_widget_set_sensitive(b, has_computer_switch(model));
		if (n)
			gtk_check_button_set_group(GTK_CHECK_BUTTON(b), GTK_CHECK_BUTTON(app->computer_check[0]));
		g_object_set_data(G_OBJECT(b), "position", GINT_TO_POINTER(n));
		g_signal_connect(b, "toggled", G_CALLBACK(on_computer_toggled), app);
		gtk_box_append(GTK_BOX(positions), b);
	}
	app->system_updating = false;
	gtk_widget_set_tooltip_text(positions, "The switch on the back, read by the firmware when it comes up:"
	                                       " changing it boots the machine again");
	grid_row(grid, 1, "Computer switch", positions);

	app->system_label = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(app->system_label), 0);
	gtk_label_set_wrap(GTK_LABEL(app->system_label), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(app->system_label), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_max_width_chars(GTK_LABEL(app->system_label), 60);
	gtk_widget_set_margin_top(app->system_label, 8);
	gtk_widget_set_margin_bottom(app->system_label, 8);
	gtk_grid_attach(GTK_GRID(grid), app->system_label, 0, 2, 3, 1);

	GtkWidget *cache = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget *clear = gtk_button_new_with_label("Clear cache");
	gtk_widget_set_halign(clear, GTK_ALIGN_START);
	g_signal_connect(clear, "clicked", G_CALLBACK(on_clear_cache), app);
	app->cache_label = gtk_label_new("");
	gtk_label_set_xalign(GTK_LABEL(app->cache_label), 0);
	gtk_box_append(GTK_BOX(cache), clear);
	gtk_box_append(GTK_BOX(cache), app->cache_label);
	gtk_widget_set_tooltip_text(cache, "Throws away the boot snapshots and factory settings kept in"
	                                   " ~/.cache/scemu: the firmware boots again the next time a machine"
	                                   " starts.  What a machine remembers is not touched.");
	grid_row(grid, 3, "Boot cache", cache);

	app->skip_boot_check = gtk_check_button_new_with_label("Skip boot animation");
	gtk_check_button_set_active(GTK_CHECK_BUTTON(app->skip_boot_check), !app->cfg.boot_animation);
	g_signal_connect(app->skip_boot_check, "toggled", G_CALLBACK(on_skip_boot_toggled), app);
	gtk_widget_set_tooltip_text(app->skip_boot_check, "The firmware's boot otherwise runs as fast as the host can,"
	                                                  " or comes out of the snapshot in the cache, and the panel"
	                                                  " lights up at once.  Clear this and it runs in the machine's"
	                                                  " own time, animation and all, from the next start on: a power"
	                                                  " cycle, another system, another position of the rear switch."
	                                                  "  A song asked for while a boot is playing cuts it short.");
	gtk_grid_attach(GTK_GRID(grid), app->skip_boot_check, 0, 4, 3, 1);

	app->sensing_check = gtk_check_button_new_with_label("Send active sensing");
	gtk_check_button_set_active(GTK_CHECK_BUTTON(app->sensing_check), app->cfg.active_sensing);
	g_signal_connect(app->sensing_check, "toggled", G_CALLBACK(on_sensing_toggled), app);
	gtk_widget_set_tooltip_text(app->sensing_check, "Send an active sensing byte (FE) out of the MIDI OUT whenever the"
	                                                " machine's own firmware or its sub CPU would.  Most MIDI software"
	                                                " does not want it; a receiver that watches for it cuts off"
	                                                " its notes when the bytes stop.");
	gtk_grid_attach(GTK_GRID(grid), app->sensing_check, 0, 5, 3, 1);

	GtkWidget *roms = gtk_button_new_with_label("ROM Files…");
	gtk_widget_set_halign(roms, GTK_ALIGN_START);
	gtk_widget_set_tooltip_text(roms, "Where the ROM images are looked for, how each system's set stands,"
	                                  " and files of your own to take in place of the ones found");
	g_signal_connect(roms, "clicked", G_CALLBACK(on_rom_files_clicked), app);
	grid_row(grid, 6, "ROM images", roms);
	system_readout(app);
	return grid;
}

/* ---------------------------------------------------------------- the ROM files window */

enum { ROM_CONTROL, ROM_INTERNAL, ROM_WAVE, ROM_KINDS };
static const char *const rom_kind_labels[ROM_KINDS] = { "Control ROM", "Internal ROM", "Wave ROMs" };
static const char *const rom_kind_tips[ROM_KINDS] = {
	"The control program, taken whatever its CRC: only its size is checked",
	"The CPU's own ROM, on the SC-55, the SC-55mkII, the SC-8820 and the SC-8850",
	"The wave ROMs descrambled and joined into one file, as a dump read out through the sound chip comes",
};

static char *rom_field(app_t *app, int kind, int row)
{
	return kind == ROM_CONTROL ? app->cfg.control[row] : kind == ROM_INTERNAL ? app->cfg.internal[row]
	                                                                          : app->cfg.wave[row];
}

static bool has_internal_rom(scemu_model_t model)
{
	return model == SCEMU_MODEL_SC55 || model == SCEMU_MODEL_SC55MK2 || model == SCEMU_MODEL_SC8820
	       || model == SCEMU_MODEL_SC8850;
}

/* the settings file's ROM keys, with the command line's over them for this run */
static void rom_source_build(app_t *app)
{
	scplay_rom_source_t *s = &app->rom_source;
	scplay_rom_source_init(s, app->cli_rom ? app->cli_rom : app->cfg.rom, app->exe_dir);
	for (int n = 0; n < CONFIG_SYSTEMS; n++)
		scplay_rom_source_override(s, config_system_names[n], app->cfg.control[n], app->cfg.internal[n],
		                           app->cfg.wave[n]);
	if (app->cli_files[ROM_CONTROL] || app->cli_files[ROM_INTERNAL] || app->cli_files[ROM_WAVE])
		scplay_rom_source_override(s, app->cli_model, app->cli_files[ROM_CONTROL], app->cli_files[ROM_INTERNAL],
		                           app->cli_files[ROM_WAVE]);
}

/* before the machine is there the window asks the loader itself; after, the machine's thread
 * owns the scan and says how each set stood at its last look */
static bool rom_status(app_t *app, scemu_model_t model, char *text, size_t size)
{
	if (app->mc)
		return machine_rom_status(app->mc, model, text, size);
	return scplay_roms_status(&app->rom_source, model, text, size);
}

static void rom_window_refresh(app_t *app)
{
	if (!app->rom_window)
		return;
	bool any = false;
	for (int n = 0; n < MACHINE_SYSTEMS; n++)
	{
		char text[512];
		const scemu_model_t model = machine_systems[n];
		const bool complete = rom_status(app, model, text, sizeof(text));
		any |= complete;
		/* which images a set lacks is in the documentation; a file of the reader's own that will
		 * not do is said, the loader's message less the model's name the row already shows */
		const char *shown = "Not available";
		if (complete)
			shown = app->mc && machine_model(app->mc) == model ? "Found, running" : "Found";
		else if (strstr(text, "override"))
		{
			const char *name = scplay_model_name(model);
			const size_t len = strlen(name);
			shown = !strncmp(text, name, len) && text[len] == ':' ? text + len + 2 : text;
		}
		gtk_label_set_text(GTK_LABEL(app->rom_status[n]), shown);
		gtk_widget_set_opacity(app->rom_status[n], complete ? 1.0 : 0.7);
	}
	if (app->rom_start)
		gtk_widget_set_sensitive(app->rom_start, any);
}

static void rom_files_show(app_t *app)
{
	const int row = app->rom_system;
	const bool internal = has_internal_rom(machine_systems[row]);
	for (int k = 0; k < ROM_KINDS; k++)
	{
		gtk_editable_set_text(GTK_EDITABLE(app->rom_entry[k]), rom_field(app, k, row));
		for (int w = 0; w < 3; w++)
			gtk_widget_set_sensitive(app->rom_file_row[k][w], k != ROM_INTERNAL || internal);
	}
}

/* a ROM key changed: into the file a moment later, and the places looked at again */
static void rom_apply(app_t *app)
{
	rom_source_build(app);
	config_touch(app);
	if (app->mc)
		machine_set_rom_source(app->mc, &app->rom_source);   /* the tick shows the statuses it brings */
	else
	{
		scplay_roms_rescan();
		rom_window_refresh(app);
	}
}

static void rom_set_path(app_t *app, const char *path)
{
	if (!strcmp(app->cfg.rom, path))
		return;
	snprintf(app->cfg.rom, sizeof(app->cfg.rom), "%s", path);
	gtk_editable_set_text(GTK_EDITABLE(app->rom_path_entry), path);
	rom_apply(app);
}

static void rom_set_file(app_t *app, int kind, const char *path)
{
	char *field = rom_field(app, kind, app->rom_system);
	if (!strcmp(field, path))
		return;
	snprintf(field, sizeof(app->cfg.control[0]), "%s", path);
	gtk_editable_set_text(GTK_EDITABLE(app->rom_entry[kind]), path);
	rom_apply(app);
}

/* an entry takes what was typed on Enter or when the focus leaves it */
static void rom_entry_take(app_t *app, GtkWidget *entry)
{
	const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
	if (entry == app->rom_path_entry)
		rom_set_path(app, text);
	for (int k = 0; k < ROM_KINDS; k++)
		if (entry == app->rom_entry[k])
			rom_set_file(app, k, text);
}

static void on_rom_entry_activate(GtkEntry *entry, gpointer user)
{
	rom_entry_take(user, GTK_WIDGET(entry));
}

static void on_rom_entry_leave(GtkEventControllerFocus *focus, gpointer user)
{
	rom_entry_take(user, gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(focus)));
}

static void on_rom_system_selected(GObject *drop, GParamSpec *pspec, gpointer user)
{
	app_t *app = user;
	(void)pspec;
	app->rom_system = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(drop));
	rom_files_show(app);
}

/* the choosers: the ROM path is a folder or a zip, an own file any file; the row they are for is
 * the widget the dialog was opened from */
static void on_rom_chosen(GObject *source, GAsyncResult *result, gpointer user)
{
	GtkWidget *button = user;
	app_t *app = g_object_get_data(G_OBJECT(button), "app");
	const int kind = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "kind"));
	const bool folder = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "folder"));
	GFile *file = folder ? gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL)
	                     : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
	if (file)
	{
		char *path = g_file_get_path(file);
		if (path)
		{
			if (kind < 0)
				rom_set_path(app, path);
			else
				rom_set_file(app, kind, path);
			g_free(path);
		}
		g_object_unref(file);
	}
	g_object_unref(button);
}

static void on_rom_choose(GtkButton *button, gpointer user)
{
	app_t *app = user;
	const int kind = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "kind"));
	const bool folder = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "folder"));
	GtkFileDialog *dialog = gtk_file_dialog_new();
	gtk_file_dialog_set_title(dialog, kind < 0 ? (folder ? "The Folder Holding the ROM Images" : "A Zip of ROM Images")
	                                           : rom_kind_labels[kind]);
	if (kind < 0 && !folder)
	{
		GtkFileFilter *filter = gtk_file_filter_new();
		gtk_file_filter_set_name(filter, "Zip archives");
		gtk_file_filter_add_pattern(filter, "*.zip");
		gtk_file_filter_add_pattern(filter, "*.ZIP");
		GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
		g_list_store_append(filters, filter);
		gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
		g_object_unref(filters);
		g_object_unref(filter);
	}
	g_object_set_data(G_OBJECT(button), "app", app);
	g_object_ref(button);
	if (folder)
		gtk_file_dialog_select_folder(dialog, GTK_WINDOW(app->rom_window), NULL, on_rom_chosen, button);
	else
		gtk_file_dialog_open(dialog, GTK_WINDOW(app->rom_window), NULL, on_rom_chosen, button);
	g_object_unref(dialog);
}

static void on_rom_clear(GtkButton *button, gpointer user)
{
	app_t *app = user;
	rom_set_file(app, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "kind")), "");
}

static GtkWidget *rom_button(app_t *app, const char *label, int kind, bool folder, GCallback handler)
{
	GtkWidget *b = gtk_button_new_with_label(label);
	g_object_set_data(G_OBJECT(b), "kind", GINT_TO_POINTER(kind));
	g_object_set_data(G_OBJECT(b), "folder", GINT_TO_POINTER(folder));
	g_signal_connect(b, "clicked", handler, app);
	return b;
}

static GtkWidget *rom_entry(app_t *app, const char *text)
{
	GtkWidget *e = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(e), text);
	gtk_widget_set_hexpand(e, TRUE);
	gtk_editable_set_width_chars(GTK_EDITABLE(e), 36);
	g_signal_connect(e, "activate", G_CALLBACK(on_rom_entry_activate), app);
	GtkEventController *focus = gtk_event_controller_focus_new();
	g_signal_connect(focus, "leave", G_CALLBACK(on_rom_entry_leave), app);
	gtk_widget_add_controller(e, focus);
	return e;
}

static GtkWidget *wrapped_label(const char *text)
{
	GtkWidget *l = gtk_label_new(text);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_max_width_chars(GTK_LABEL(l), 64);
	return l;
}

static void on_rom_start(GtkButton *button, gpointer user)
{
	app_t *app = user;
	(void)button;
	app->rom_started = true;
	g_main_loop_quit(app->loop);
}

static void on_rom_quit(GtkButton *button, gpointer user)
{
	app_t *app = user;
	(void)button;
	if (app->rom_first)
		g_main_loop_quit(app->loop);
	else
		gtk_widget_set_visible(app->rom_window, FALSE);
}

static gboolean on_rom_close(GtkWindow *w, gpointer user)
{
	app_t *app = user;
	(void)w;
	if (!app->rom_first)
		return FALSE;   /* hidden, as the window hides on close */
	g_main_loop_quit(app->loop);
	return TRUE;
}

/* first: no machine could start, and the window stands alone with Start and Quit; why is the
 * loader's message, shown at the top */
static void rom_window_show(app_t *app, bool first, const char *why)
{
	if (app->rom_window && app->rom_first != first)
	{
		gtk_window_destroy(GTK_WINDOW(app->rom_window));
		app->rom_window = NULL;
	}
	if (!app->rom_window)
	{
		app->rom_first = first;
		GtkWidget *w = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(w), "ROM Files");
		gtk_window_set_hide_on_close(GTK_WINDOW(w), !first);
		g_signal_connect(w, "close-request", G_CALLBACK(on_rom_close), app);

		GtkWidget *grid = settings_grid();
		int y = 0;
		if (first)
		{
			char text[768];
			snprintf(text, sizeof(text), "%s", why);
			gtk_grid_attach(GTK_GRID(grid), wrapped_label(text), 0, y++, 4, 1);
		}
		gtk_grid_attach(GTK_GRID(grid),
		                wrapped_label("Choose the folder or zip that holds your ROM images."),
		                0, y++, 4, 1);

		app->rom_path_entry = rom_entry(app, app->cfg.rom);
		gtk_widget_set_tooltip_text(app->rom_path_entry, "A folder, looked into one level of subfolders deep,"
		                                                 " or a zip");
		grid_row(grid, y, "ROM folder or zip", app->rom_path_entry);
		gtk_grid_attach(GTK_GRID(grid), rom_button(app, "Folder…", -1, true, G_CALLBACK(on_rom_choose)), 2, y, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), rom_button(app, "Zip…", -1, false, G_CALLBACK(on_rom_choose)), 3, y++, 1, 1);

		GtkWidget *found = gtk_grid_new();
		gtk_grid_set_row_spacing(GTK_GRID(found), 2);
		gtk_grid_set_column_spacing(GTK_GRID(found), 12);
		gtk_widget_set_margin_top(found, 6);
		gtk_widget_set_margin_bottom(found, 6);
		for (int n = 0; n < MACHINE_SYSTEMS; n++)
		{
			GtkWidget *name = gtk_label_new(scplay_model_label(machine_systems[n]));
			gtk_label_set_xalign(GTK_LABEL(name), 0);
			gtk_widget_set_valign(name, GTK_ALIGN_START);
			gtk_grid_attach(GTK_GRID(found), name, 0, n, 1, 1);
			app->rom_status[n] = wrapped_label("");
			gtk_widget_set_hexpand(app->rom_status[n], TRUE);
			gtk_grid_attach(GTK_GRID(found), app->rom_status[n], 1, n, 1, 1);
		}
		gtk_grid_attach(GTK_GRID(grid), found, 0, y++, 4, 1);

		GtkWidget *own = gtk_label_new(NULL);
		gtk_label_set_markup(GTK_LABEL(own), "<b>Overrides</b>");
		gtk_label_set_xalign(GTK_LABEL(own), 0);
		gtk_widget_set_margin_top(own, 6);
		gtk_grid_attach(GTK_GRID(grid), own, 0, y++, 4, 1);
		gtk_grid_attach(GTK_GRID(grid),
		                wrapped_label("ROMs are automatically matched by their contents, alternatively you may"
		                              " specify your own files below"),
		                0, y++, 4, 1);

		GtkStringList *systems = gtk_string_list_new(NULL);
		for (int n = 0; n < MACHINE_SYSTEMS; n++)
			gtk_string_list_append(systems, scplay_model_label(machine_systems[n]));
		app->rom_system_drop = gtk_drop_down_new(G_LIST_MODEL(systems), NULL);
		if (app->mc)
		{
			const int row = machine_system_index(machine_model(app->mc));
			app->rom_system = row < 0 ? 0 : row;
		}
		gtk_drop_down_set_selected(GTK_DROP_DOWN(app->rom_system_drop), (guint)app->rom_system);
		g_signal_connect(app->rom_system_drop, "notify::selected", G_CALLBACK(on_rom_system_selected), app);
		grid_row(grid, y++, "System", app->rom_system_drop);

		for (int k = 0; k < ROM_KINDS; k++)
		{
			app->rom_entry[k] = rom_entry(app, "");
			gtk_widget_set_tooltip_text(app->rom_entry[k], rom_kind_tips[k]);
			app->rom_file_row[k][0] = grid_row(grid, y, rom_kind_labels[k], app->rom_entry[k]);
			app->rom_file_row[k][1] = app->rom_entry[k];
			GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			gtk_box_append(GTK_BOX(buttons), rom_button(app, "File…", k, false, G_CALLBACK(on_rom_choose)));
			gtk_box_append(GTK_BOX(buttons), rom_button(app, "Clear", k, false, G_CALLBACK(on_rom_clear)));
			app->rom_file_row[k][2] = buttons;
			gtk_grid_attach(GTK_GRID(grid), buttons, 2, y++, 2, 1);
		}

		if (app->cli_rom || app->cli_files[ROM_CONTROL] || app->cli_files[ROM_INTERNAL] || app->cli_files[ROM_WAVE])
			gtk_grid_attach(GTK_GRID(grid),
			                wrapped_label("The command line's --rom, --control, --internal and --wave stand over"
			                              " these for this run."),
			                0, y++, 4, 1);

		GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		gtk_widget_set_halign(actions, GTK_ALIGN_END);
		gtk_widget_set_margin_top(actions, 8);
		gtk_box_append(GTK_BOX(actions), rom_button(app, first ? "Quit" : "Close", 0, false, G_CALLBACK(on_rom_quit)));
		app->rom_start = NULL;
		if (first)
		{
			app->rom_start = gtk_button_new_with_label("Start");
			gtk_widget_add_css_class(app->rom_start, "suggested-action");
			g_signal_connect(app->rom_start, "clicked", G_CALLBACK(on_rom_start), app);
			gtk_box_append(GTK_BOX(actions), app->rom_start);
		}
		gtk_grid_attach(GTK_GRID(grid), actions, 0, y++, 4, 1);

		gtk_window_set_child(GTK_WINDOW(w), grid);
		app->rom_window = w;
		rom_files_show(app);
	}
	/* over the window it was opened from: the Settings window, or the panel */
	GtkWidget *parent = app->settings_window && gtk_widget_get_visible(app->settings_window) ? app->settings_window
	                                                                                        : app->window;
	if (parent)
		gtk_window_set_transient_for(GTK_WINDOW(app->rom_window), GTK_WINDOW(parent));
	rom_window_refresh(app);
	gtk_window_present(GTK_WINDOW(app->rom_window));
}

static void on_rom_files_clicked(GtkButton *button, gpointer user)
{
	(void)button;
	rom_window_show(user, false, NULL);
}

/* ---------------------------------------------------------------- the settings window */

#define SETTINGS_TAB_AUDIO 0
#define SETTINGS_TAB_INTERFACE 1
#define SETTINGS_TAB_SYSTEM 2

static void settings_show(app_t *app, int tab)
{
	if (!app->settings_window)
	{
		GtkWidget *w = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(w), "Settings");
		gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(app->window));
		gtk_window_set_hide_on_close(GTK_WINDOW(w), TRUE);
		gtk_window_set_default_size(GTK_WINDOW(w), 480, -1);

		app->notebook = gtk_notebook_new();
		gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), audio_page(app), gtk_label_new("Audio"));
		gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), interface_page(app), gtk_label_new("Interface"));
		gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), system_page(app), gtk_label_new("System"));
		gtk_window_set_child(GTK_WINDOW(w), app->notebook);
		app->settings_window = w;
	}
	gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), tab);
	gtk_window_present(GTK_WINDOW(app->settings_window));
}

/* ---------------------------------------------------------------- the logo menu */

static void about_show(app_t *app)
{
	machine_rom_info_t info;
	machine_rom_info(app->mc, &info);
	char text[900];
	snprintf(text, sizeof(text), "%s, control ROM %s\nROMs: %s\nRendering at %u Hz",
	         info.label, info.version[0] ? info.version : "unknown", info.origin, info.rate);
	GtkWidget *d = gtk_about_dialog_new();
	gtk_about_dialog_set_program_name(GTK_ABOUT_DIALOG(d), "SoundCarcass");
	gtk_about_dialog_set_version(GTK_ABOUT_DIALOG(d), GIT_VERSION);
	gtk_about_dialog_set_comments(GTK_ABOUT_DIALOG(d), text);
	gtk_about_dialog_set_license_type(GTK_ABOUT_DIALOG(d), GTK_LICENSE_BSD_3);
	gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(app->window));
	gtk_window_set_modal(GTK_WINDOW(d), TRUE);
	gtk_window_present(GTK_WINDOW(d));
}

static void on_menu_open(GSimpleAction *a, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	const char *what = g_action_get_name(G_ACTION(a));
	if (!strcmp(what, "playlist"))
		playlist_show(app);
	else if (!strcmp(what, "audio"))
		settings_show(app, SETTINGS_TAB_AUDIO);
	else if (!strcmp(what, "interface"))
		settings_show(app, SETTINGS_TAB_INTERFACE);
	else if (!strcmp(what, "system"))
		settings_show(app, SETTINGS_TAB_SYSTEM);
	else
		about_show(app);
}

static void on_menu_send_reset(GSimpleAction *a, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	size_t size;
	const uint8_t *msg = machine_reset_message((machine_reset_t)g_variant_get_int32(parameter), &size);
	if (msg)
		machine_send(app->mc, msg, size);
}

static void on_menu_send_map(GSimpleAction *a, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	uint8_t bytes[128];
	size_t n = scemu_map_selection((scemu_map_t)g_variant_get_int32(parameter), bytes, sizeof(bytes));
	if (n)
		machine_send(app->mc, bytes, n);
}

static void menu_append(GMenu *menu, const char *label, const char *action, int parameter)
{
	GMenuItem *item = g_menu_item_new(label, NULL);
	g_menu_item_set_action_and_target_value(item, action, parameter < 0 ? NULL : g_variant_new_int32(parameter));
	g_menu_append_item(menu, item);
	g_object_unref(item);
}

static void logo_menu(app_t *app, double x, double y)
{
	if (!app->logo_popover)
	{
		static const GActionEntry entries[] =
		{
			{ "playlist", on_menu_open, NULL, NULL, NULL, { 0 } },
			{ "audio", on_menu_open, NULL, NULL, NULL, { 0 } },
			{ "interface", on_menu_open, NULL, NULL, NULL, { 0 } },
			{ "system", on_menu_open, NULL, NULL, NULL, { 0 } },
			{ "about", on_menu_open, NULL, NULL, NULL, { 0 } },
			{ "send-reset", on_menu_send_reset, "i", NULL, NULL, { 0 } },
			{ "send-map", on_menu_send_map, "i", NULL, NULL, { 0 } },
		};
		GSimpleActionGroup *group = g_simple_action_group_new();
		g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), app);
		gtk_widget_insert_action_group(app->area, "logo", G_ACTION_GROUP(group));
		g_object_unref(group);

		GMenu *send = g_menu_new();
		for (int r = MACHINE_RESET_GM; r < MACHINE_RESET_COUNT; r++)
			menu_append(send, machine_reset_names[r], "logo.send-reset", r);
		GMenu *maps = g_menu_new();
		static const char *const map_names[] = { NULL, "SC-55 map", "SC-88 map", "SC-88Pro map", "SC-8850 map" };
		for (int m = SCEMU_MAP_SC55; m <= SCEMU_MAP_SC8850; m++)
		{
			char label[64];
			snprintf(label, sizeof(label), "Set all parts to the %s", map_names[m]);
			menu_append(maps, label, "logo.send-map", m);
		}
		g_menu_append_section(send, NULL, G_MENU_MODEL(maps));
		g_object_unref(maps);

		GMenu *menu = g_menu_new();
		GMenu *windows = g_menu_new();
		menu_append(windows, "Playlist and MIDI", "logo.playlist", -1);
		menu_append(windows, "Audio", "logo.audio", -1);
		menu_append(windows, "Interface", "logo.interface", -1);
		menu_append(windows, "System", "logo.system", -1);
		g_menu_append_submenu(windows, "Send", G_MENU_MODEL(send));
		g_menu_append_section(menu, NULL, G_MENU_MODEL(windows));
		GMenu *about = g_menu_new();
		menu_append(about, "About SoundCarcass", "logo.about", -1);
		g_menu_append_section(menu, NULL, G_MENU_MODEL(about));
		g_object_unref(send);
		g_object_unref(windows);
		g_object_unref(about);

		app->logo_popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
		g_object_unref(menu);
		gtk_widget_set_parent(app->logo_popover, app->area);
		gtk_popover_set_has_arrow(GTK_POPOVER(app->logo_popover), FALSE);
	}
	GdkRectangle at = { (int)x, (int)y, 1, 1 };
	gtk_popover_set_pointing_to(GTK_POPOVER(app->logo_popover), &at);
	gtk_popover_popup(GTK_POPOVER(app->logo_popover));
}

/* the menu on the model name: the systems whose ROMs are there, the SB-55 under them, and a reset */
static void on_menu_system(GSimpleAction *action, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	scemu_model_t model = (scemu_model_t)g_variant_get_int32(parameter);
	g_simple_action_set_state(action, parameter);
	if (model == machine_model(app->mc))
		return;
	machine_set_model(app->mc, model);
	snprintf(app->cfg.model, sizeof(app->cfg.model), "%s", scplay_model_name(model));
	config_touch(app);
}

static void on_menu_reset(GSimpleAction *action, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	controls_power_cycle(&app->ctl);
}

/* the SB-55 check: the Brush's panel shown or hidden */
static void on_menu_sb55(GSimpleAction *action, GVariant *parameter, gpointer user)
{
	app_t *app = user;
	brush_toggle(app);
	g_simple_action_set_state(action, g_variant_new_boolean(app->brush_engaged));
}

static void system_menu(app_t *app, double x, double y)
{
	if (!app->system_popover)
	{
		GSimpleActionGroup *group = g_simple_action_group_new();
		GSimpleAction *model = g_simple_action_new_stateful("model", G_VARIANT_TYPE_INT32,
		                                                    g_variant_new_int32((int)machine_model(app->mc)));
		g_signal_connect(model, "activate", G_CALLBACK(on_menu_system), app);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(model));
		GSimpleAction *reset = g_simple_action_new("reset", NULL);
		g_signal_connect(reset, "activate", G_CALLBACK(on_menu_reset), app);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(reset));
		GSimpleAction *sb55 = g_simple_action_new_stateful("sb55", NULL, g_variant_new_boolean(app->brush_engaged));
		g_signal_connect(sb55, "activate", G_CALLBACK(on_menu_sb55), app);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(sb55));
		gtk_widget_insert_action_group(app->area, "system", G_ACTION_GROUP(group));
		app->system_model_action = model;
		app->system_sb55_action = sb55;
		g_object_unref(reset);
		g_object_unref(group);

		GMenu *menu = g_menu_new();
		GMenu *models = g_menu_new();
		unsigned have = machine_models_available(app->mc);
		for (int n = 0; n < MACHINE_SYSTEMS; n++)
			if (have & (1u << machine_systems[n]))
				menu_append(models, scplay_model_label(machine_systems[n]), "system.model", (int)machine_systems[n]);
		g_menu_append_section(menu, NULL, G_MENU_MODEL(models));
		GMenu *brush = g_menu_new();
		menu_append(brush, "SB-55", "system.sb55", -1);
		g_menu_append_section(menu, NULL, G_MENU_MODEL(brush));
		GMenu *actions = g_menu_new();
		menu_append(actions, "Reset", "system.reset", -1);
		g_menu_append_section(menu, NULL, G_MENU_MODEL(actions));
		g_object_unref(models);
		g_object_unref(brush);
		g_object_unref(actions);

		app->system_popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
		g_object_unref(menu);
		gtk_widget_set_parent(app->system_popover, app->area);
		gtk_popover_set_has_arrow(GTK_POPOVER(app->system_popover), FALSE);
	}
	g_simple_action_set_state(app->system_model_action, g_variant_new_int32((int)machine_model(app->mc)));
	g_simple_action_set_state(app->system_sb55_action, g_variant_new_boolean(app->brush_engaged));
	GdkRectangle at = { (int)x, (int)y, 1, 1 };
	gtk_popover_set_pointing_to(GTK_POPOVER(app->system_popover), &at);
	gtk_popover_popup(GTK_POPOVER(app->system_popover));
}

/* ---------------------------------------------------------------- the panel */

static void draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer user)
{
	app_t *app = user;
	int w = panel_width(app->panel), h = panel_height(app->panel);
	if (panel_dirty(app->panel))
		panel_render(app->panel, app->frame, (size_t)w);
	/* a fresh wrapper each time: the toolkit may keep a snapshot of the last one */
	cairo_surface_t *surface = cairo_image_surface_create_for_data((unsigned char *)app->frame, CAIRO_FORMAT_RGB24,
	                                                               w, h, w * (int)sizeof(uint32_t));
	cairo_surface_set_device_scale(surface, app->scale, app->scale);
	cairo_set_source_surface(cr, surface, 0, 0);
	cairo_paint(cr);
	cairo_surface_destroy(surface);
}

/* the bake for a panel at the size setting: the glass's dot pitch, 4 and 8 on
 * the 88 family, 3 and 6 on the SC-8850, 7 and 14 pixels a millimetre on the
 * SC-8820 */
static int panel_pitch_for(panel_model_t model, int size)
{
	return panel_sizes[model][size >= 8 ? 1 : 0].pitch;
}

/* what the panel shows of the machine: one of the two kinds of glass, and the lamps */
static void panel_glass(panel_t *p, const machine_state_t *st)
{
	if (st->has_glcd)
		panel_set_glcd(p, &st->glcd);
	else
		panel_set_lcd(p, &st->lcd);
	panel_set_leds(p, st->leds);
}

/* another model's panel, or the same one at the other size: the old one goes
 * once nothing points at it any more */
static void panel_rebuild(app_t *app, panel_model_t model, int size)
{
	panel_t *p = panel_create(model, panel_pitch_for(model, size) * app->scale);
	if (!p)
		return;
	panel_t *old = app->panel;
	app->size = size;
	app->panel = p;
	int w = panel_width(p), h = panel_height(p);
	free(app->frame);
	app->frame = calloc((size_t)w * h, sizeof(uint32_t));
	controls_set_panel(&app->ctl, p);
	panel_destroy(old);
	/* the glass and the lamps come with the snapshot, whose generation has
	 * already passed; give the new panel the last one */
	panel_glass(p, &app->state);
	gtk_widget_set_size_request(app->area, w / app->scale, h / app->scale);
	gtk_widget_queue_draw(app->area);
	brush_resize(app);
}

static void panel_switch(app_t *app, panel_model_t model)
{
	if (model != panel_model(app->panel))
		panel_rebuild(app, model, app->size);
}

static void set_title(app_t *app)
{
	char title[512];
	/* a machine whose power key is its own is never off, it stands by */
	const char *power = !app->ctl.power ? " (off)" : app->ctl.standby ? " (standby)" : "";
	if (app->state.song[0])
		snprintf(title, sizeof(title), "%s%s%s — %s", app->state.title[0] ? app->state.title : app->state.song,
		         app->paused ? " (paused)" : "", power, machine_model_label(app->mc));
	else
		snprintf(title, sizeof(title), "%s%s", machine_model_label(app->mc), power);
	gtk_window_set_title(GTK_WINDOW(app->window), title);
}

/* ---------------------------------------------------------------- the Sound Brush */

/* the SB-55's keys, by the elements of its panel; -1 for what is not a key */
static int brush_key_of(int e)
{
	switch (e)
	{
	case PANEL_SWITCH_POWER: return BRUSH_KEY_POWER;
	case PANEL_BUTTON_EJECT: return BRUSH_KEY_EJECT;
	case PANEL_BUTTON_SONG_LEFT: return BRUSH_KEY_SONG_LEFT;
	case PANEL_BUTTON_SONG_RIGHT: return BRUSH_KEY_SONG_RIGHT;
	case PANEL_BUTTON_PROG: return BRUSH_KEY_PROG;
	case PANEL_BUTTON_SET: return BRUSH_KEY_SET;
	case PANEL_BUTTON_TEMPO_LEFT: return BRUSH_KEY_TEMPO_LEFT;
	case PANEL_BUTTON_TEMPO_RIGHT: return BRUSH_KEY_TEMPO_RIGHT;
	case PANEL_BUTTON_RND: return BRUSH_KEY_RND;
	case PANEL_BUTTON_CLEAR: return BRUSH_KEY_CLEAR;
	case PANEL_BUTTON_PAUSE: return BRUSH_KEY_PAUSE;
	case PANEL_BUTTON_REC: return BRUSH_KEY_REC;
	case PANEL_BUTTON_SINGLE: return BRUSH_KEY_SINGLE;
	case PANEL_BUTTON_REPT: return BRUSH_KEY_REPT;
	case PANEL_BUTTON_STOP: return BRUSH_KEY_STOP;
	case PANEL_BUTTON_PLAY: return BRUSH_KEY_PLAY;
	case PANEL_BUTTON_REW: return BRUSH_KEY_REW;
	case PANEL_BUTTON_FF: return BRUSH_KEY_FF;
	default: return -1;
	}
}

static const panel_sprite_id_t brush_lamp_sprite[BRUSH_LAMP_COUNT] = {
	PANEL_SPRITE_LED_PAUSE, PANEL_SPRITE_LED_REC, PANEL_SPRITE_LED_PLAY, PANEL_SPRITE_LED_PROG, PANEL_SPRITE_LED_RND,
	PANEL_SPRITE_LED_SINGLE, PANEL_SPRITE_LED_REPT, PANEL_SPRITE_LED_STANDBY, PANEL_SPRITE_LED_DISK,
};

static const char *song_path(app_t *app, int song)
{
	return song >= 0 && song < (int)app->songs->len ? g_ptr_array_index(app->songs, song) : NULL;
}

static void brush_act_load(void *user, int song)
{
	app_t *app = user;
	const char *path = song_path(app, song);
	if (!path)
		return;
	machine_load(app->mc, path);
	app->loaded_song = song;
}

static void brush_act_start(void *user, int song, uint64_t frame)
{
	app_t *app = user;
	const char *path = song_path(app, song);
	if (!path)
		return;
	if (song != app->loaded_song || !app->state.loaded)
	{
		machine_load(app->mc, path);
		app->loaded_song = song;
	}
	machine_start_song(app->mc, frame);
	app->paused = false;
}

static void brush_act_stop(void *user)
{
	app_t *app = user;
	machine_stop_song(app->mc);
	app->paused = false;
}

static void brush_act_pause(void *user, bool paused)
{
	app_t *app = user;
	machine_pause(app->mc, paused);
	app->paused = paused;
}

static void brush_act_seek(void *user, uint32_t bar)
{
	app_t *app = user;
	machine_seek_bar(app->mc, bar);
}

static void brush_act_tempo(void *user, double factor)
{
	app_t *app = user;
	machine_set_tempo(app->mc, factor);
}

static void brush_act_eject(void *user)
{
	songs_clear(user);
}

static void brush_act_settings(void *user)
{
	app_t *app = user;
	app->cfg.sb55_interval = app->brush.interval;
	app->cfg.sb55_auto_play = app->brush.auto_play;
	app->cfg.sb55_auto_rewind = app->brush.auto_rewind;
	config_touch(app);
}

/* the take, once the recording ends: kept where the file dialog says and put on the list */
typedef struct take
{
	app_t *app;
	uint8_t *bytes;
	size_t size;
} take_t;

static void on_take_saved(GObject *source, GAsyncResult *result, gpointer user)
{
	take_t *take = user;
	app_t *app = take->app;
	GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, NULL);
	if (file)
	{
		char *path = g_file_get_path(file);
		GError *err = NULL;
		if (path && g_file_set_contents(path, (const char *)take->bytes, (gssize)take->size, &err))
		{
			songs_add(app, path);
			list_select(app, app->current);
		}
		else
		{
			GtkAlertDialog *alert = gtk_alert_dialog_new("The recording could not be saved: %s",
			                                             err ? err->message : "no path");
			gtk_alert_dialog_show(alert, GTK_WINDOW(app->window));
			g_object_unref(alert);
		}
		g_clear_error(&err);
		g_free(path);
		g_object_unref(file);
	}
	free(take->bytes);
	free(take);
}

static void brush_act_record(void *user, bool on, int tempo)
{
	app_t *app = user;
	machine_record(app->mc, on);
	if (on)
		return;
	size_t size;
	uint8_t *bytes = machine_recording(app->mc, tempo, &size);
	if (!bytes)
		return;
	take_t *take = malloc(sizeof(*take));
	if (!take)
	{
		free(bytes);
		return;
	}
	take->app = app;
	take->bytes = bytes;
	take->size = size;
	GtkFileDialog *dialog = gtk_file_dialog_new();
	gtk_file_dialog_set_title(dialog, "Save the Recording");
	GDateTime *now = g_date_time_new_now_local();
	char *name = g_date_time_format(now, "Recording %Y-%m-%d %H.%M.mid");
	gtk_file_dialog_set_initial_name(dialog, name);
	g_free(name);
	g_date_time_unref(now);
	if (app->songs->len)
	{
		/* beside the last song on the list */
		char *dir = g_path_get_dirname(g_ptr_array_index(app->songs, app->songs->len - 1));
		GFile *folder = g_file_new_for_path(dir);
		gtk_file_dialog_set_initial_folder(dialog, folder);
		g_object_unref(folder);
		g_free(dir);
	}
	GtkWindow *parent = GTK_WINDOW(app->brush_window && gtk_widget_get_visible(app->brush_window) ? app->brush_window
	                                                                                              : app->window);
	gtk_file_dialog_save(dialog, parent, NULL, on_take_saved, take);
	g_object_unref(dialog);
}

static const brush_actions_t brush_actions = {
	brush_act_load, brush_act_start, brush_act_stop, brush_act_pause, brush_act_seek, brush_act_tempo,
	brush_act_eject, brush_act_settings, brush_act_record
};

/* the Brush's display and lamps onto its panel, and the disk in its slot */
static void brush_paint(app_t *app)
{
	if (!app->brush_panel)
		return;
	panel_set_digits(app->brush_panel, brush_digits(&app->brush));
	uint32_t lamps = brush_lamps(&app->brush);
	for (int n = 0; n < BRUSH_LAMP_COUNT; n++)
		panel_set_lit(app->brush_panel, brush_lamp_sprite[n], (lamps >> n) & 1);
	panel_set_lit(app->brush_panel, PANEL_SPRITE_SLOT_DISK, app->songs->len > 0);
	if (panel_dirty(app->brush_panel))
		gtk_widget_queue_draw(app->brush_area);
}

/* the Brush's turn: the player's state in, the list's highlight and its panel out */
static void brush_tick_app(app_t *app)
{
	brush_player_t pl;
	pl.loaded = app->state.loaded && app->loaded_song >= 0;
	pl.ended = app->state.ended;
	pl.bar = app->state.bar;
	pl.bars = app->state.bars;
	pl.tempo = app->state.tempo;
	pl.frame = app->state.frame;
	pl.reads = app->state.reads;
	brush_tick(&app->brush, now_ms(), &pl);
	int song = brush_song(&app->brush);
	if (song != app->current)
	{
		app->current = song;
		list_select(app, song);
	}
	if (brush_dirty(&app->brush) || app->brush_panel)
		brush_paint(app);
}

/* a key of the Brush pressed and let go, from the toolbar or the keyboard */
static void brush_press(app_t *app, brush_key_t key)
{
	uint64_t now = now_ms();
	brush_key(&app->brush, key, true, now);
	brush_key(&app->brush, key, false, now);
	brush_tick_app(app);
}

/* the bake for the Brush at the window's size setting: 8 pixels a millimetre for the small
 * panel, 16 for the large one and for a HiDPI screen, then scaled down to the module's width */
static int brush_pitch_for(const app_t *app)
{
	return app->size >= SIZE_LARGE || app->scale > 1 ? 16 : 8;
}

/* the Brush's panel is as wide as the module's, whatever the module: its frame is scaled to fit */
static double brush_scale(const app_t *app)
{
	double logical = (double)panel_width(app->panel) / app->scale;
	return panel_width(app->brush_panel) / logical;
}

/* Docked, the Brush stands on the module: under its panel is the gap its rubber feet make, so the
 * two faces do not meet edge to edge.  Sizes in millimetres of the SB-55's 218 mm face. */
#define BRUSH_MM 218.0
#define FEET_MM 5.0             /* the gap: the feet's height */
#define FOOT_W_MM 18.0
#define FOOT_IN_MM 16.0         /* from the case's end to a foot */

static bool brush_docked(const app_t *app) { return app->cfg.sb55_dock; }

/* a millimetre of the Brush's face in the window's logical pixels */
static double brush_mm(const app_t *app)
{
	return panel_width(app->brush_panel) / brush_scale(app) / BRUSH_MM;
}

static void draw_feet(cairo_t *cr, double y, double width, double mm)
{
	double h = FEET_MM * mm;
	/* the gap: the case's underside in shadow, lighter towards the module's top it stands on */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.02, 0.02, 0.025);
	cairo_pattern_add_color_stop_rgb(g, 0.55, 0.05, 0.05, 0.06);
	cairo_pattern_add_color_stop_rgb(g, 1, 0.11, 0.11, 0.125);
	cairo_rectangle(cr, 0, y, width, h);
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	/* the feet: black rubber under the front corners, round-cornered at the bottom, lit from the top left */
	double w = FOOT_W_MM * mm, r = 0.8 * mm;
	for (int n = 0; n < 2; n++)
	{
		double x = n ? width - FOOT_IN_MM * mm - w : FOOT_IN_MM * mm;
		cairo_new_path(cr);
		cairo_move_to(cr, x, y);
		cairo_line_to(cr, x + w, y);
		cairo_line_to(cr, x + w, y + h - r);
		cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
		cairo_line_to(cr, x + r, y + h);
		cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
		cairo_close_path(cr);
		cairo_pattern_t *f = cairo_pattern_create_linear(x, 0, x + w, 0);
		cairo_pattern_add_color_stop_rgb(f, 0, 0.13, 0.13, 0.14);
		cairo_pattern_add_color_stop_rgb(f, 0.3, 0.25, 0.25, 0.27);
		cairo_pattern_add_color_stop_rgb(f, 1, 0.08, 0.08, 0.09);
		cairo_set_source(cr, f);
		cairo_fill_preserve(cr);
		cairo_pattern_destroy(f);
		cairo_pattern_t *v = cairo_pattern_create_linear(0, y, 0, y + h);
		cairo_pattern_add_color_stop_rgba(v, 0, 0, 0, 0, 0.6);
		cairo_pattern_add_color_stop_rgba(v, 0.35, 0, 0, 0, 0);
		cairo_pattern_add_color_stop_rgba(v, 1, 0, 0, 0, 0.35);
		cairo_set_source(cr, v);
		cairo_fill(cr);
		cairo_pattern_destroy(v);
	}
}

static void brush_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer user)
{
	app_t *app = user;
	panel_t *p = app->brush_panel;
	int w = panel_width(p), h = panel_height(p);
	if (panel_dirty(p))
		panel_render(p, app->brush_frame, (size_t)w);
	cairo_surface_t *surface = cairo_image_surface_create_for_data((unsigned char *)app->brush_frame, CAIRO_FORMAT_RGB24,
	                                                               w, h, w * (int)sizeof(uint32_t));
	double s = brush_scale(app);
	cairo_surface_set_device_scale(surface, s, s);
	cairo_set_source_surface(cr, surface, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_rectangle(cr, 0, 0, w / s, h / s);
	cairo_fill(cr);
	cairo_surface_destroy(surface);
	if (brush_docked(app))
		draw_feet(cr, h / s, w / s, brush_mm(app));
}

static void brush_resize(app_t *app)
{
	if (!app->brush_area)
		return;
	int pitch = brush_pitch_for(app);
	if (!app->brush_panel || panel_pitch(app->brush_panel) != pitch)
	{
		panel_t *p = panel_create(PANEL_MODEL_SB55, pitch);
		if (!p)
			return;
		panel_destroy(app->brush_panel);
		app->brush_panel = p;
		free(app->brush_frame);
		app->brush_frame = calloc((size_t)panel_width(p) * panel_height(p), sizeof(uint32_t));
		app->brush_pressed = -1;
		panel_set_clear(&app->brush_queued);
		panel_set_clear(&app->brush_held);
	}
	double s = brush_scale(app);
	int w = (int)(panel_width(app->brush_panel) / s + 0.5), h = (int)(panel_height(app->brush_panel) / s + 0.5);
	if (brush_docked(app))
		h += (int)(FEET_MM * brush_mm(app) + 0.5);
	gtk_widget_set_size_request(app->brush_area, w, h);
	brush_paint(app);
	gtk_widget_queue_draw(app->brush_area);
}

static void brush_release_held(app_t *app)
{
	uint64_t now = now_ms();
	for (int e = 0; e < PANEL_ELEMENT_COUNT; e++)
	{
		if (panel_set_has(&app->brush_held, e))
			brush_key(&app->brush, (brush_key_t)brush_key_of(e), false, now);
		if (panel_set_has(&app->brush_held, e) || panel_set_has(&app->brush_queued, e))
			panel_set_pressed(app->brush_panel, (panel_element_t)e, false);
	}
	panel_set_clear(&app->brush_held);
	panel_set_clear(&app->brush_queued);
}

/* the element of the Brush's panel a key is, or -1 */
static int brush_element_of(brush_key_t key)
{
	for (int e = 0; e < PANEL_ELEMENT_COUNT; e++)
		if (brush_key_of(e) == (int)key)
			return e;
	return -1;
}

/* The Brush's keys under the mouse, the way the module's are: the left button presses, a plain
 * right-click queues a key to go down with the next left-click (the manual's "simultaneously"),
 * Shift and the right button hold one down from now ("while holding"), and all of them come up
 * with the left button; while the left button holds one half of a ◀ ▶ pair the right button
 * presses the other half for as long as it is down, which runs the value through at speed.
 * The slot takes files; the MIDI IN 2 jack opens the list. */
static gboolean on_brush_button(GtkEventControllerLegacy *c, GdkEvent *event, gpointer user)
{
	app_t *app = user;
	GdkEventType type = gdk_event_get_event_type(event);
	if (type != GDK_BUTTON_PRESS && type != GDK_BUTTON_RELEASE)
		return FALSE;
	guint button = gdk_button_event_get_button(event);
	uint64_t now = now_ms();
	panel_t *p = app->brush_panel;
	if (type == GDK_BUTTON_PRESS)
	{
		double s = brush_scale(app);
		int e = panel_hit(p, (int)(app->brush_x * s), (int)(app->brush_y * s));
		int key = e >= 0 ? brush_key_of(e) : -1;
		if (e < 0)
			return TRUE;
		if (button == GDK_BUTTON_PRIMARY)
		{
			if (key >= 0)
			{
				for (int q = 0; q < PANEL_ELEMENT_COUNT; q++)
					if (panel_set_has(&app->brush_queued, q))
						brush_key(&app->brush, (brush_key_t)brush_key_of(q), true, now);
				panel_set_union(&app->brush_held, &app->brush_queued);
				panel_set_clear(&app->brush_queued);
				app->brush_pressed = e;
				panel_set_pressed(p, (panel_element_t)e, true);
				brush_key(&app->brush, (brush_key_t)key, true, now);
			}
			else if (e == PANEL_DISK_SLOT)
				on_add_clicked(NULL, app);
			else if (e == PANEL_JACK_MIDI_IN_B)
				playlist_show(app);
		}
		else if (button == GDK_BUTTON_SECONDARY && app->brush_pressed >= 0)
		{
			int other = brush_partner((brush_key_t)brush_key_of(app->brush_pressed));
			int oe = other >= 0 ? brush_element_of((brush_key_t)other) : -1;
			if (oe >= 0 && app->brush_opposite < 0)
			{
				app->brush_opposite = oe;
				panel_set_pressed(p, (panel_element_t)oe, true);
				brush_key(&app->brush, (brush_key_t)other, true, now);
			}
		}
		else if (button == GDK_BUTTON_SECONDARY && key >= 0)
		{
			GdkModifierType mods = gdk_event_get_modifier_state(event);
			if (panel_set_has(&app->brush_held, e) || panel_set_has(&app->brush_queued, e))
			{
				if (panel_set_has(&app->brush_held, e))
					brush_key(&app->brush, (brush_key_t)key, false, now);
				panel_set_remove(&app->brush_held, e);
				panel_set_remove(&app->brush_queued, e);
			}
			else if (mods & GDK_SHIFT_MASK)
			{
				panel_set_add(&app->brush_held, e);
				brush_key(&app->brush, (brush_key_t)key, true, now);
			}
			else
				panel_set_add(&app->brush_queued, e);
			panel_set_pressed(p, (panel_element_t)e, panel_set_has(&app->brush_held, e) || panel_set_has(&app->brush_queued, e));
		}
	}
	else if (button == GDK_BUTTON_SECONDARY && app->brush_opposite >= 0)
	{
		int oe = app->brush_opposite;
		app->brush_opposite = -1;
		panel_set_pressed(p, (panel_element_t)oe, false);
		brush_key(&app->brush, (brush_key_t)brush_key_of(oe), false, now);
	}
	else if (button == GDK_BUTTON_PRIMARY && app->brush_pressed >= 0)
	{
		int e = app->brush_pressed;
		app->brush_pressed = -1;
		panel_set_pressed(p, (panel_element_t)e, false);
		brush_key(&app->brush, (brush_key_t)brush_key_of(e), false, now);
		if (app->brush_opposite >= 0)
		{
			int oe = app->brush_opposite;
			app->brush_opposite = -1;
			panel_set_pressed(p, (panel_element_t)oe, false);
			brush_key(&app->brush, (brush_key_t)brush_key_of(oe), false, now);
		}
		if (!panel_set_empty(&app->brush_held) || !panel_set_empty(&app->brush_queued))
			brush_release_held(app);
	}
	brush_tick_app(app);
	if (panel_dirty(p))
		gtk_widget_queue_draw(app->brush_area);
	return TRUE;
}

static void on_brush_motion(GtkEventControllerMotion *c, double x, double y, gpointer user)
{
	app_t *app = user;
	app->brush_x = x;
	app->brush_y = y;
}

/* The panel hidden: the list runs as it always did from here, with the song and the pause as the
 * Brush left them; a song it was about to start after its interval starts now, and the title
 * message stops. */
static void brush_hide(app_t *app)
{
	if (!app->brush_engaged)
		return;
	if (app->brush.recording)
		brush_press(app, BRUSH_KEY_REC);
	gtk_widget_set_visible(app->brush_area, FALSE);
	if (app->brush_window)
		gtk_widget_set_visible(app->brush_window, FALSE);
	app->brush_engaged = false;
	machine_set_brush(app->mc, false);
	app->paused = app->brush.paused;
	app->current = brush_song(&app->brush);
	if (app->brush.countdown)
		play_index(app, app->current);
	app->cfg.sb55_window = false;
	config_touch(app);
}

/* the Brush takes the list as it stands */
static void brush_engage(app_t *app)
{
	if (app->brush_engaged)
		return;
	app->brush_engaged = true;
	bool playing = app->current >= 0 && app->loaded_song == app->current && (app->state.playing || app->paused);
	brush_attach(&app->brush, (int)app->songs->len, app->current, playing, app->paused, now_ms());
	machine_set_brush(app->mc, true);
	brush_tick_app(app);
}

static gboolean on_key(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType mods, gpointer user);

static gboolean on_brush_close(GtkWindow *w, gpointer user)
{
	brush_hide(user);
	return TRUE;
}

/* The Brush's panel where the setting puts it: docked above the module's in the module's window
 * (a toolkit window cannot be placed beside another or made to follow it, nor on Wayland at all,
 * so the two stack in one, which grows and shrinks with the panel shown or hidden), or in a window
 * of its own.  Moved between the two as the setting changes, shown or not. */
static void brush_place(app_t *app)
{
	GtkWidget *area = app->brush_area;
	if (!area)
		return;
	GtkWidget *parent = gtk_widget_get_parent(area);
	bool dock = brush_docked(app);
	if (!dock && !app->brush_window)
	{
		GtkWidget *w = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(w), "Sound Brush");
		gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(app->window));
		gtk_window_set_hide_on_close(GTK_WINDOW(w), TRUE);
		gtk_window_set_resizable(GTK_WINDOW(w), FALSE);
		g_signal_connect(w, "close-request", G_CALLBACK(on_brush_close), app);
		GtkEventController *key = gtk_event_controller_key_new();
		g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), app);
		gtk_widget_add_controller(w, key);
		app->brush_window = w;
	}
	GtkWidget *wanted = dock ? app->column : app->brush_window;
	if (parent != wanted)
	{
		g_object_ref(area);
		if (parent == app->column)
			gtk_box_remove(GTK_BOX(app->column), area);
		else if (parent)
			gtk_window_set_child(GTK_WINDOW(app->brush_window), NULL);
		if (dock)
			gtk_box_prepend(GTK_BOX(app->column), area);
		else
			gtk_window_set_child(GTK_WINDOW(app->brush_window), area);
		g_object_unref(area);
	}
	brush_resize(app);
	if (app->brush_engaged)
	{
		if (dock)
		{
			if (app->brush_window)
				gtk_widget_set_visible(app->brush_window, FALSE);
			gtk_widget_set_visible(area, TRUE);
		}
		else
		{
			gtk_widget_set_visible(area, TRUE);
			gtk_window_present(GTK_WINDOW(app->brush_window));
		}
		/* the toolkit keeps a hidden widget's last measurement through a size request set while it was
		 * hidden (the module's panel changed with the Brush away), and shows it at the old size */
		gtk_widget_queue_resize(area);
	}
}

static void brush_show(app_t *app)
{
	if (!app->brush_area)
	{
		app->brush_area = gtk_drawing_area_new();
		gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app->brush_area), brush_draw, app, NULL);
		GtkEventController *buttons = gtk_event_controller_legacy_new();
		g_signal_connect(buttons, "event", G_CALLBACK(on_brush_button), app);
		gtk_widget_add_controller(app->brush_area, buttons);
		GtkEventController *motion = gtk_event_controller_motion_new();
		g_signal_connect(motion, "motion", G_CALLBACK(on_brush_motion), app);
		gtk_widget_add_controller(app->brush_area, motion);
		GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
		g_signal_connect(drop, "drop", G_CALLBACK(on_files_dropped), app);
		gtk_widget_add_controller(app->brush_area, GTK_EVENT_CONTROLLER(drop));
		gtk_widget_set_visible(app->brush_area, FALSE);
		brush_place(app);
		if (!app->brush_panel)
		{
			fprintf(stderr, "scgui: no panel artwork for the Sound Brush\n");
			return;
		}
	}
	brush_engage(app);
	brush_place(app);
	app->cfg.sb55_window = true;
	config_touch(app);
}

static void brush_toggle(app_t *app)
{
	if (app->brush_engaged)
		brush_hide(app);
	else
		brush_show(app);
}

static gboolean on_tick(gpointer user)
{
	app_t *app = user;
	machine_state_t st;
	machine_snapshot(app->mc, &st);
	if (st.generation != app->seen_generation)
	{
		bool finished_now = st.finished && !app->state.finished;
		app->seen_generation = st.generation;
		bool song_changed = strcmp(st.song, app->state.song) != 0 || strcmp(st.title, app->state.title) != 0
		                    || st.paused != app->state.paused;
		app->state = st;
		panel_glass(app->panel, &st);
		if (app->settings_window && gtk_widget_get_visible(app->settings_window))
		{
			audio_readout(app);
			system_readout(app);
		}
		if (app->rom_window && gtk_widget_get_visible(app->rom_window))
			rom_window_refresh(app);
		if (song_changed)
			set_title(app);
		if (!app->brush_engaged && finished_now && app->current >= 0 && app->current + 1 < (int)app->songs->len)
			play_index(app, app->current + 1);
		if (!st.booting && st.power)
		{
			unsigned ms = controls_boot_done(&app->ctl);
			if (ms)
				g_timeout_add(ms, macro_done, app);
		}
	}
	scemu_model_t model = machine_model(app->mc);
	if (model != app->shown_model)
	{
		app->shown_model = model;
		set_title(app);
		system_readout(app);
		panel_switch(app, panel_model_for(model));
		controls_set_soft_power(&app->ctl, scplay_model_standby_key(model));
	}
	panel_set_standby(app->panel, !app->ctl.power);
	const bool standby = ((st.leds >> SCEMU_LED_STANDBY) & 1) != 0;
	controls_set_standby(&app->ctl, standby);
	if (standby != app->shown_standby)
	{
		app->shown_standby = standby;
		set_title(app);
	}
	if (panel_dirty(app->panel))
		gtk_widget_queue_draw(app->area);
	if (app->brush_engaged)
		brush_tick_app(app);
	return G_SOURCE_CONTINUE;
}

/* ---------------------------------------------------------------- the panel's actions */

static void act_key(void *user, scemu_button_t b, bool down)
{
	app_t *app = user;
	machine_button(app->mc, b, down);
}

static void act_key_after(void *user, scemu_button_t b, bool down, unsigned ms)
{
	app_t *app = user;
	machine_button_after(app->mc, b, down, ms);
}

static void act_dial(void *user, int steps)
{
	app_t *app = user;
	machine_dial(app->mc, steps);
}

static void act_power(void *user, bool on)
{
	app_t *app = user;
	machine_power(app->mc, on);
	if (!on)
	{
		if (app->brush_engaged)
			brush_stop(&app->brush, now_ms());
		else
		{
			app->current = -1;
			list_select(app, -1);
		}
		app->loaded_song = -1;
	}
	set_title(app);
}

static void act_knob(void *user, float turn)
{
	app_t *app = user;
	machine_set_gain(app->mc, turn * turn);
	app->cfg.volume = turn;
	volume_readout(app);
	config_touch(app);
}

static void combo_menu(app_t *app, int element, double x, double y);

static void act_combo_menu(void *user, panel_element_t e, double x, double y)
{
	app_t *app = user;
	combo_menu(app, e, x / app->scale, y / app->scale);
}

static void act_element(void *user, panel_element_t e, double x, double y)
{
	app_t *app = user;
	switch (e)
	{
	case PANEL_JACK_MIDI_IN_B:
		playlist_show(app);
		break;
	case PANEL_JACK_PHONES:
		settings_show(app, SETTINGS_TAB_AUDIO);
		break;
	case PANEL_LOGO:
		logo_menu(app, x / app->scale, y / app->scale);
		break;
	case PANEL_LOGO_MODEL:
		system_menu(app, x / app->scale, y / app->scale);
		break;
	default:
		break;
	}
}

static const controls_actions_t actions = {
	act_key, act_key_after, act_dial, act_power, act_knob, act_element, act_combo_menu
};

/* ---------------------------------------------------------------- the combination menu */

static void on_combo_enter(GtkEventControllerMotion *m, double x, double y, gpointer user)
{
	app_t *app = user;
	GtkWidget *item = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(m));
	controls_highlight(&app->ctl, &combos[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "combo"))], true);
}

static void on_combo_leave(GtkEventControllerMotion *m, gpointer user)
{
	app_t *app = user;
	GtkWidget *item = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(m));
	controls_highlight(&app->ctl, &combos[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "combo"))], false);
}

static void on_combo_closed(GtkPopover *popover, gpointer user)
{
	app_t *app = user;
	controls_highlight_clear(&app->ctl);
}

static gboolean macro_done(gpointer user)
{
	app_t *app = user;
	controls_macro_done(&app->ctl);
	return G_SOURCE_REMOVE;
}

static void on_combo_chosen(GtkButton *b, gpointer user)
{
	app_t *app = user;
	const combo_t *c = &combos[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "combo"))];
	gtk_popover_popdown(GTK_POPOVER(app->combo_popover));
	unsigned ms = controls_play_combo(&app->ctl, c);
	if (ms)
		g_timeout_add(ms, macro_done, app);
}

static void combo_menu(app_t *app, int element, double x, double y)
{
	int button = panel_element_button((panel_element_t)element);
	int count = combos_for(panel_model(app->panel), (scemu_button_t)button, app->combo_ids, 64);
	/* holding one half and pressing the other is a mouse gesture here, not a menu entry */
	int kept = 0;
	for (int n = 0; n < count; n++)
		if (strcmp(combos[app->combo_ids[n]].name, "the value will change faster") != 0)
			app->combo_ids[kept++] = app->combo_ids[n];
	count = kept;
	if (count == 0)
		return;
	if (!app->combo_popover)
	{
		app->combo_popover = gtk_popover_new();
		gtk_widget_set_parent(app->combo_popover, app->area);
		g_signal_connect(app->combo_popover, "closed", G_CALLBACK(on_combo_closed), app);
	}
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	for (int n = 0; n < count; n++)
	{
		const combo_t *c = &combos[app->combo_ids[n]];
		char keys[300], *name = g_markup_escape_text(c->name, -1);
		combo_text(c, keys, sizeof(keys));
		char *keys_markup = g_markup_escape_text(keys, -1);
		char *mode = g_markup_escape_text(c->mode ? c->mode : "any mode", -1);
		char *markup = g_strdup_printf("<b>%s</b>  <small><i>%s</i></small>\n<small>%s</small>", name, mode, keys_markup);
		g_free(mode);
		GtkWidget *label = gtk_label_new(NULL);
		gtk_label_set_markup(GTK_LABEL(label), markup);
		gtk_label_set_xalign(GTK_LABEL(label), 0);
		g_free(markup);
		g_free(keys_markup);
		g_free(name);
		GtkWidget *item = gtk_button_new();
		gtk_button_set_child(GTK_BUTTON(item), label);
		gtk_button_set_has_frame(GTK_BUTTON(item), FALSE);
		char tip[400];
		snprintf(tip, sizeof(tip), "%s  (%s)", c->effect, c->page);
		gtk_widget_set_tooltip_text(item, tip);
		g_object_set_data(G_OBJECT(item), "combo", GINT_TO_POINTER(app->combo_ids[n]));
		g_signal_connect(item, "clicked", G_CALLBACK(on_combo_chosen), app);
		GtkEventController *hover = gtk_event_controller_motion_new();
		g_signal_connect(hover, "enter", G_CALLBACK(on_combo_enter), app);
		g_signal_connect(hover, "leave", G_CALLBACK(on_combo_leave), app);
		gtk_widget_add_controller(item, hover);
		gtk_box_append(GTK_BOX(box), item);
	}
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 420);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 320);
	gtk_popover_set_child(GTK_POPOVER(app->combo_popover), scroll);
	GdkRectangle at = { (int)x, (int)y, 1, 1 };
	gtk_popover_set_pointing_to(GTK_POPOVER(app->combo_popover), &at);
	gtk_popover_popup(GTK_POPOVER(app->combo_popover));
}

static void on_motion(GtkEventControllerMotion *c, double x, double y, gpointer user)
{
	app_t *app = user;
	app->pointer_x = x;
	app->pointer_y = y;
	controls_motion(&app->ctl, x * app->scale, y * app->scale);
}

/* the raw button events: the toolkit's click gestures track one button at
 * a time and end the first press when a second button joins, which is
 * exactly the gesture the pairs want */
static gboolean on_button_event(GtkEventControllerLegacy *c, GdkEvent *event, gpointer user)
{
	app_t *app = user;
	GdkEventType type = gdk_event_get_event_type(event);
	if (type != GDK_BUTTON_PRESS && type != GDK_BUTTON_RELEASE)
		return FALSE;
	guint button = gdk_button_event_get_button(event);
	if (type == GDK_BUTTON_PRESS)
	{
		GdkModifierType gdk = gdk_event_get_modifier_state(event);
		unsigned mods = (gdk & GDK_SHIFT_MASK ? CONTROLS_SHIFT : 0) | (gdk & GDK_CONTROL_MASK ? CONTROLS_CONTROL : 0);
		controls_press(&app->ctl, (int)button, mods, app->pointer_x * app->scale, app->pointer_y * app->scale);
	}
	else
		controls_release(&app->ctl, (int)button);
	return TRUE;
}

static gboolean on_scroll(GtkEventControllerScroll *c, double dx, double dy, gpointer user)
{
	app_t *app = user;
	return controls_scroll(&app->ctl, app->pointer_x * app->scale, app->pointer_y * app->scale, dy) ? TRUE : FALSE;
}

static gboolean on_key(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType mods, gpointer user)
{
	app_t *app = user;
	switch (keyval)
	{
	case GDK_KEY_space:
		on_pause_clicked(NULL, app);
		return TRUE;
	case GDK_KEY_n:
		on_next_clicked(NULL, app);
		return TRUE;
	case GDK_KEY_p:
		on_prev_clicked(NULL, app);
		return TRUE;
	case GDK_KEY_s:
		on_stop_clicked(NULL, app);
		return TRUE;
	case GDK_KEY_l:
		playlist_show(app);
		return TRUE;
	case GDK_KEY_b:
		brush_toggle(app);
		return TRUE;
	case GDK_KEY_q:
	case GDK_KEY_Escape:
		g_main_loop_quit(app->loop);
		return TRUE;
	default:
		return FALSE;
	}
}

static gboolean on_close(GtkWindow *w, gpointer user)
{
	app_t *app = user;
	g_main_loop_quit(app->loop);
	return FALSE;
}

/* ---------------------------------------------------------------- main */

int main(int argc, char **argv)
{
	options_t opt;
	app_t app;
	memset(&app, 0, sizeof(app));
	app.songs = g_ptr_array_new_with_free_func(g_free);
	app.current = -1;
	app.menu_index = -1;
	for (int n = 0; n < MIDI_SLOTS; n++)
		app.midi_choice[n] = -1;
	app.audio_choice = -1;

	config_defaults(&app.cfg);
	if (config_path(app.config_file, sizeof(app.config_file)))
	{
		char complaint[512] = "";
		if (!config_load(&app.cfg, app.config_file, complaint, sizeof(complaint)))
			fprintf(stderr, "scgui: cannot read %s\n", app.config_file);
		else if (complaint[0])
			fprintf(stderr, "scgui: %s\n", complaint);
	}
	options_from_config(&app.cfg, &opt);

	int rc = parse_options(argc, argv, &opt, app.songs);
	if (rc <= 0)
		return rc == 0 ? 0 : 2;

	app.reset = (machine_reset_t)word_index(reset_words, MACHINE_RESET_COUNT, app.cfg.reset, MACHINE_RESET_GS);
	app.rate_choice = nearest_index(output_rates, RATE_CHOICES, (int)opt.audio_rate);
	app.block_choice = nearest_index(block_sizes, BLOCK_CHOICES, app.cfg.audio_block);
	app.device_count = audio_list(app.devices, AUDIO_DEVICES_MAX);
	for (int n = 0; n < app.device_count; n++)
		if (app.cfg.audio_device[0] && !strcmp(app.devices[n].name, app.cfg.audio_device))
			app.audio_choice = n;

	gtk_init();

	session_exe_directory(argv[0], app.exe_dir, sizeof(app.exe_dir));
	app.cli_rom = opt.rom != (app.cfg.rom[0] ? app.cfg.rom : NULL) ? opt.rom : NULL;
	app.cli_model = opt.model;
	app.cli_files[ROM_CONTROL] = opt.control;
	app.cli_files[ROM_INTERNAL] = opt.internal;
	app.cli_files[ROM_WAVE] = opt.wave;
	if ((opt.control || opt.internal || opt.wave) && scplay_model_index(opt.model) < 0)
	{
		fprintf(stderr, "scgui: unknown model %s\n", opt.model);
		return 2;
	}
	rom_source_build(&app);
	machine_options_t mo = { opt.model, &app.rom_source, opt.map, opt.midi_rate, opt.active_sensing,
	                         { 0 },
	                         opt.tail, opt.keep_settings, opt.no_cache, opt.no_audio, opt.boot_animation,
	                         app.audio_choice >= 0 ? app.devices[app.audio_choice].index : -1,
	                         (unsigned)block_sizes[app.block_choice],
	                         (unsigned)output_rates[app.rate_choice] };
	for (int n = 0; n < MACHINE_SYSTEMS; n++)
		mo.computer[n] = opt.computer[n];
	char err[512];
	app.mc = machine_start(&mo, err, sizeof(err));
	if (!app.mc && strncmp(err, "unknown model", 13) != 0)
	{
		/* no set to start: the ROM files window, alone, until one is there and Start is pressed */
		fprintf(stderr, "scgui: %s\n", err);
		/* the window says it shortly: the images each set takes are in the documentation */
		char why[768];
		const int asked = scplay_model_index(mo.model);
		if (asked < 0)
			snprintf(why, sizeof(why), "%s", strstr(err, "no ROM images at all")
			                                     ? "No ROM images were found.  Show scgui where they are."
			                                     : "No system's ROM set is complete.");
		else if (strstr(err, "override"))
			snprintf(why, sizeof(why), "The %s could not start: %s", scplay_model_label((scemu_model_t)asked),
			         err + strlen(mo.model) + 2);
		else
			snprintf(why, sizeof(why), "The %s's ROM images are not available.",
			         scplay_model_label((scemu_model_t)asked));
		app.loop = g_main_loop_new(NULL, FALSE);
		rom_window_show(&app, true, why);
		g_main_loop_run(app.loop);
		g_main_loop_unref(app.loop);
		app.loop = NULL;
		gtk_window_destroy(GTK_WINDOW(app.rom_window));
		app.rom_window = NULL;
		if (!app.rom_started)
		{
			if (app.config_timer)
				g_source_remove(app.config_timer);
			if (app.config_file[0])
				config_save(&app.cfg, app.config_file);
			return 1;
		}
		char status[512];
		const int wanted = scplay_model_index(mo.model);
		if (wanted >= 0 && !scplay_roms_status(&app.rom_source, (scemu_model_t)wanted, status, sizeof(status)))
			mo.model = NULL;   /* the system asked for is still short: the best one there */
		app.mc = machine_start(&mo, err, sizeof(err));
	}
	if (!app.mc)
	{
		fprintf(stderr, "scgui: %s\n", err);
		return 1;
	}

	app.shown_model = machine_model(app.mc);
	machine_set_reset(app.mc, app.reset);
	/* the ties the file remembers, by the device's name; one whose device is
	 * not here now keeps its place in the file for the next time */
	app.port_count = machine_midi_list(app.mc, app.ports, MIDI_PORTS_MAX);
	for (int slot = 0; slot < MIDI_SLOTS; slot++)
	{
		if (!app.cfg.midi[slot][0])
			continue;
		for (int n = 0; n < app.port_count; n++)
		{
			bool fits = midi_slot_is_input[slot] ? app.ports[n].readable : app.ports[n].writable;
			if (fits && !strcmp(app.ports[n].name, app.cfg.midi[slot]))
				app.midi_choice[slot] = n;
		}
		if (app.midi_choice[slot] >= 0)
			midi_apply(&app, slot);
	}

	app.window = gtk_window_new();
	app.scale = gtk_widget_get_scale_factor(app.window);
	app.size = opt.size;
	panel_model_t pm = panel_model_for(machine_model(app.mc));
	app.panel = panel_create(pm, panel_pitch_for(pm, app.size) * app.scale);
	if (!app.panel)
	{
		app.scale = 1;
		app.panel = panel_create(pm, panel_pitch_for(pm, app.size));
	}
	if (!app.panel)
	{
		fprintf(stderr, "scgui: no panel artwork for size %d\n", opt.size);
		machine_stop(app.mc);
		return 1;
	}
	int w = panel_width(app.panel), h = panel_height(app.panel);
	app.frame = calloc((size_t)w * h, sizeof(uint32_t));

	app.area = gtk_drawing_area_new();
	gtk_widget_set_size_request(app.area, w / app.scale, h / app.scale);
	gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app.area), draw, &app, NULL);
	app.column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append(GTK_BOX(app.column), app.area);
	gtk_window_set_child(GTK_WINDOW(app.window), app.column);
	gtk_window_set_resizable(GTK_WINDOW(app.window), FALSE);

	GtkEventController *buttons = gtk_event_controller_legacy_new();
	g_signal_connect(buttons, "event", G_CALLBACK(on_button_event), &app);
	gtk_widget_add_controller(app.area, buttons);
	GtkEventController *motion = gtk_event_controller_motion_new();
	g_signal_connect(motion, "motion", G_CALLBACK(on_motion), &app);
	gtk_widget_add_controller(app.area, motion);
	GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
	g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), &app);
	gtk_widget_add_controller(app.area, scroll);
	GtkEventController *key = gtk_event_controller_key_new();
	g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), &app);
	gtk_widget_add_controller(app.window, key);
	g_signal_connect(app.window, "close-request", G_CALLBACK(on_close), &app);

	app.map = opt.map;
	controls_init(&app.ctl, app.panel, &actions, &app);
	controls_set_swap_buttons(&app.ctl, app.cfg.swap_buttons);
	controls_set_knob(&app.ctl, app.cfg.volume);
	controls_set_soft_power(&app.ctl, scplay_model_standby_key(app.shown_model));
	machine_set_gain(app.mc, app.ctl.knob * app.ctl.knob);
	set_title(&app);   /* the title carries the power, which controls_init has only just set */
	gtk_window_present(GTK_WINDOW(app.window));
	/* the Brush; with its panel shown from the last time, the files on the command line are its
	 * disk and play whatever auto play says, otherwise the first one plays as it always did */
	brush_init(&app.brush, &brush_actions, &app);
	app.brush.interval = app.cfg.sb55_interval;
	app.brush.auto_play = app.cfg.sb55_auto_play;
	app.brush.auto_rewind = app.cfg.sb55_auto_rewind;
	app.brush.seed = (uint32_t)g_get_monotonic_time();
	app.brush_pressed = app.brush_opposite = -1;
	app.loaded_song = -1;
	if (app.cfg.sb55_window)
		brush_show(&app);
	if (app.songs->len)
	{
		if (!app.brush_engaged)
			play_index(&app, 0);
		else if (app.brush.auto_play)
			brush_select(&app.brush, 0, true, now_ms());
		else
			brush_select(&app.brush, 0, false, now_ms());
	}

	app.loop = g_main_loop_new(NULL, FALSE);
	guint tick = g_timeout_add(33, on_tick, &app);
	g_main_loop_run(app.loop);
	g_source_remove(tick);
	if (app.config_timer)
		g_source_remove(app.config_timer);
	if (app.config_file[0])
		config_save(&app.cfg, app.config_file);

	machine_stop(app.mc);
	if (app.combo_popover)
		gtk_widget_unparent(app.combo_popover);
	if (app.logo_popover)
		gtk_widget_unparent(app.logo_popover);
	if (app.system_popover)
	{
		gtk_widget_unparent(app.system_popover);
		g_object_unref(app.system_model_action);
		g_object_unref(app.system_sb55_action);
	}
	if (app.brush_window)
		gtk_window_destroy(GTK_WINDOW(app.brush_window));
	gtk_window_destroy(GTK_WINDOW(app.window));
	free(app.frame);
	free(app.brush_frame);
	panel_destroy(app.panel);
	panel_destroy(app.brush_panel);
	g_ptr_array_free(app.songs, TRUE);
	g_main_loop_unref(app.loop);
	return 0;
}
