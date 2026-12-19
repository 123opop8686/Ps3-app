#include <curl/curl.h>
#include <io/pad.h>
#include <net/net.h>
#include <net/netctl.h>
#include <sys/memory.h>
#include <sysutil/osk.h>
#include <sysutil/sysutil.h>
#include <tiny3d.h>
#include <libfont.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCREEN_W 848
#define SCREEN_H 512
#define MAX_ROOM 40
#define MAX_USER 40
#define MAX_TEXT 2000
#define MAX_MESSAGES 128
#define VISIBLE_MESSAGES 10
#define RESPONSE_LIMIT (512 * 1024)
#define FIREBASE_ROOT "https://football-game-2176c-default-rtdb.firebaseio.com"
#define CA_FILE "/dev_hdd0/game/SQLK00001/USRDIR/cacert.pem"
#define FONT_FILE "/dev_hdd0/game/SQLK00001/USRDIR/font8x8_basic.bin"

typedef struct {
	char sender[128];
	char text[MAX_TEXT + 1];
} ChatMessage;

typedef struct {
	char *data;
	size_t length;
	size_t capacity;
} HttpBuffer;

static ChatMessage messages[MAX_MESSAGES];
static size_t message_count;
static size_t scroll_older;
static char room_code[MAX_ROOM + 1];
static char user_name[MAX_USER + 1];
static char ui_status[160] = "Press X to enter a room.";
static int in_room;
static int running = 1;
static int osk_running;
static int osk_done;
static int osk_result_ok;
static int network_initialized;
static int network_control_initialized;
static sys_mem_container_t osk_container;
static u16 osk_output_text[2048];
static oskCallbackReturnParam osk_output;

static u32 *font_texture;
static u8 font_bitmap[128 * 8];

static void draw_background(u32 color)
{
	tiny3d_SetPolygon(TINY3D_QUADS);
	tiny3d_VertexPos(0, 0, 65535);
	tiny3d_VertexColor(color);
	tiny3d_VertexPos(SCREEN_W, 0, 65535);
	tiny3d_VertexPos(SCREEN_W, SCREEN_H, 65535);
	tiny3d_VertexPos(0, SCREEN_H, 65535);
	tiny3d_End();
}

static void draw_text(float x, float y, const char *text, u32 color, int size)
{
	char visible[1024];
	size_t i;
	size_t n = strlen(text);

	if (n >= sizeof(visible))
		n = sizeof(visible) - 1;
	for (i = 0; i < n; ++i) {
		unsigned char c = (unsigned char)text[i];
		visible[i] = (c >= 32 && c <= 126) ? (char)c : '?';
	}
	visible[n] = '\0';

	SetFontSize(size, size + 4);
	SetFontColor(color, 0x00000000);
	DrawString(x, y, visible);
}

static void draw_scene(void)
{
	size_t start, end, i;
	char line[256];
	float y;

	tiny3d_Clear(0xff0b111a, TINY3D_CLEAR_ALL);
	tiny3d_Project2D();
	draw_background(0xff0b111a);
	draw_text(32, 24, "SQUADLINK PS3", 0xff70aaff, 28);
	draw_text(32, 64, in_room ? "SQUARE: SEND   TRIANGLE: REFRESH   CIRCLE: BACK" :
		  "PRESS X TO ENTER A ROOM", 0xffd8e2f0, 16);

	if (!in_room) {
		draw_text(32, 160, "ROOM CODE AND USER NAME ARE ENTERED WITH THE PS3 KEYBOARD.",
			  0xffb5c3d6, 16);
		draw_text(32, 212, ui_status, 0xffffcc66, 16);
	} else {
		snprintf(line, sizeof(line), "ROOM: %s    USER: %s", room_code, user_name);
		draw_text(32, 92, line, 0xff8fdda2, 16);
		draw_text(32, 122, ui_status, 0xffffcc66, 16);
		end = message_count > scroll_older ? message_count - scroll_older : 0;
		start = end > VISIBLE_MESSAGES ? end - VISIBLE_MESSAGES : 0;
		y = 158.0f;
		for (i = start; i < end; ++i) {
			snprintf(line, sizeof(line), "%s: %.45s",
				 messages[i].sender, messages[i].text);
			draw_text(32, y, line, 0xffedf2f7, 16);
			y += 32.0f;
		}
		if (message_count == 0)
			draw_text(32, 180, "NO MESSAGES YET", 0xffb5c3d6, 16);
	}

	tiny3d_Flip();
}

static void append_utf8(char *dst, size_t capacity, size_t *used, u32 cp)
{
	char bytes[4];
	size_t count;
	size_t i;

	if (cp <= 0x7f) {
		bytes[0] = (char)cp;
		count = 1;
	} else if (cp <= 0x7ff) {
		bytes[0] = (char)(0xc0 | (cp >> 6));
		bytes[1] = (char)(0x80 | (cp & 0x3f));
		count = 2;
	} else if (cp <= 0xffff) {
		bytes[0] = (char)(0xe0 | (cp >> 12));
		bytes[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
		bytes[2] = (char)(0x80 | (cp & 0x3f));
		count = 3;
	} else {
		bytes[0] = (char)(0xf0 | (cp >> 18));
		bytes[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
		bytes[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
		bytes[3] = (char)(0x80 | (cp & 0x3f));
		count = 4;
	}
	if (*used + count >= capacity)
		return;
	for (i = 0; i < count; ++i)
		dst[(*used)++] = bytes[i];
	dst[*used] = '\0';
}

static size_t utf8_to_utf16(const char *src, u16 *dst, size_t capacity)
{
	size_t i = 0, out = 0;
	while (src[i] && out + 1 < capacity) {
		u32 cp;
		unsigned char c = (unsigned char)src[i++];
		if (c < 0x80) {
			cp = c;
		} else if ((c & 0xe0) == 0xc0 && src[i]) {
			cp = ((u32)(c & 0x1f) << 6) |
			     ((unsigned char)src[i++] & 0x3f);
		} else if ((c & 0xf0) == 0xe0 && src[i] && src[i + 1]) {
			cp = ((u32)(c & 0x0f) << 12) |
			     (((unsigned char)src[i] & 0x3f) << 6) |
			     ((unsigned char)src[i + 1] & 0x3f);
			i += 2;
		} else if ((c & 0xf8) == 0xf0 && src[i] && src[i + 1] && src[i + 2]) {
			cp = ((u32)(c & 0x07) << 18) |
			     (((unsigned char)src[i] & 0x3f) << 12) |
			     (((unsigned char)src[i + 1] & 0x3f) << 6) |
			     ((unsigned char)src[i + 2] & 0x3f);
			i += 3;
		} else {
			cp = '?';
		}
		if (cp <= 0xffff) {
			dst[out++] = (u16)cp;
		} else if (out + 2 < capacity) {
			cp -= 0x10000;
			dst[out++] = (u16)(0xd800 | (cp >> 10));
			dst[out++] = (u16)(0xdc00 | (cp & 0x3ff));
		}
	}
	dst[out] = 0;
	return out;
}

static void utf16_to_utf8(const u16 *src, char *dst, size_t capacity)
{
	size_t i = 0, used = 0;
	if (capacity == 0)
		return;
	dst[0] = '\0';
	while (src[i] && used + 4 < capacity) {
		u32 cp = src[i++];
		if (cp >= 0xd800 && cp <= 0xdbff && src[i] >= 0xdc00 && src[i] <= 0xdfff) {
			cp = 0x10000 + (((cp - 0xd800) << 10) | (src[i++] - 0xdc00));
		}
		append_utf8(dst, capacity, &used, cp);
	}
}

static void sysutil_callback(u64 status, u64 param, void *userdata)
{
	(void)param;
	(void)userdata;
	if (status == SYSUTIL_EXIT_GAME) {
		running = 0;
	} else if (status == SYSUTIL_OSK_INPUT_CANCELED) {
		oskAbort();
		oskUnloadAsync(&osk_output);
	} else if (status == SYSUTIL_OSK_DONE) {
		oskUnloadAsync(&osk_output);
	} else if (status == SYSUTIL_OSK_UNLOADED) {
		osk_result_ok = (osk_output.res == OSK_OK);
		osk_done = 1;
		osk_running = 0;
	}
}

static int open_keyboard(const char *prompt, const char *initial, char *result,
			 size_t result_capacity)
{
	u16 prompt16[128];
	u16 initial16[2048];
	oskInputFieldInfo input;
	oskParam params;
	int rc;

	if (result_capacity < 2)
		return 0;
	memset(prompt16, 0, sizeof(prompt16));
	memset(initial16, 0, sizeof(initial16));
	memset(osk_output_text, 0, sizeof(osk_output_text));
	utf8_to_utf16(prompt, prompt16, sizeof(prompt16) / sizeof(prompt16[0]));
	utf8_to_utf16(initial ? initial : "", initial16,
		      sizeof(initial16) / sizeof(initial16[0]));

	input.message = prompt16;
	input.startText = initial16;
	input.maxLength = (s32)(sizeof(osk_output_text) / sizeof(osk_output_text[0]) - 1);
	params.allowedPanels = OSK_PANEL_TYPE_DEFAULT | OSK_PANEL_TYPE_LATIN;
	params.firstViewPanel = OSK_PANEL_TYPE_DEFAULT;
	params.controlPoint.x = 0.0f;
	params.controlPoint.y = 0.0f;
	params.prohibitFlags = OSK_PROHIBIT_RETURN;
	osk_output.res = OSK_ABORT;
	osk_output.len = input.maxLength;
	osk_output.str = osk_output_text;
	osk_done = 0;
	osk_result_ok = 0;

	rc = oskSetInitialInputDevice(OSK_DEVICE_PAD);
	if (rc == 0)
		rc = oskSetKeyLayoutOption(OSK_FULLKEY_PANEL);
	if (rc == 0)
		rc = oskLoadAsync(osk_container, &params, &input);
	if (rc != 0) {
		snprintf(ui_status, sizeof(ui_status), "Keyboard error: 0x%08x", rc);
		return 0;
	}

	osk_running = 1;
	while (osk_running && running) {
		sysUtilCheckCallback();
		draw_scene();
	}
	if (!running || !osk_done || !osk_result_ok)
		return 0;

	utf16_to_utf8(osk_output.str, result, result_capacity);
	return result[0] != '\0';
}

static const char *skip_space(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		++p;
	return p;
}

static int hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static const char *skip_json_string(const char *p)
{
	if (*p++ != '"')
		return NULL;
	while (*p) {
		if (*p == '"')
			return p + 1;
		if (*p == '\\') {
			if (!p[1])
				return NULL;
			p += 2;
		} else {
			++p;
		}
	}
	return NULL;
}

static const char *decode_json_string(const char *p, char *out, size_t capacity)
{
	size_t used = 0;
	if (*p++ != '"')
		return NULL;
	if (capacity)
		out[0] = '\0';
	while (*p && *p != '"') {
		u32 cp;
		if (*p != '\\') {
			if (capacity > 1 && used + 1 < capacity) {
				out[used++] = *p;
				out[used] = '\0';
			}
			++p;
			continue;
		}
		++p;
		switch (*p++) {
		case '"': cp = '"'; break;
		case '\\': cp = '\\'; break;
		case '/': cp = '/'; break;
		case 'b': cp = '\b'; break;
		case 'f': cp = '\f'; break;
		case 'n': cp = '\n'; break;
		case 'r': cp = '\r'; break;
		case 't': cp = '\t'; break;
		case 'u': {
			int a, b;
			if (!p[0] || !p[1] || !p[2] || !p[3])
				return NULL;
			a = hex_value(p[0]);
			b = hex_value(p[1]);
			int c = hex_value(p[2]), d = hex_value(p[3]);
			if (a < 0 || b < 0 || c < 0 || d < 0)
				return NULL;
			cp = (u32)((a << 12) | (b << 8) | (c << 4) | d);
			p += 4;
			if (cp >= 0xd800 && cp <= 0xdbff && p[0] == '\\' && p[1] == 'u') {
				int e, f, g, h;
				u32 low;
				if (!p[2] || !p[3] || !p[4] || !p[5])
					return NULL;
				e = hex_value(p[2]);
				f = hex_value(p[3]);
				g = hex_value(p[4]);
				h = hex_value(p[5]);
				if (e < 0 || f < 0 || g < 0 || h < 0)
					return NULL;
				low = (u32)((e << 12) | (f << 8) | (g << 4) | h);
				if (low >= 0xdc00 && low <= 0xdfff) {
					cp = 0x10000 + (((cp - 0xd800) << 10) | (low - 0xdc00));
					p += 6;
				}
			}
			if (cp >= 0xd800 && cp <= 0xdfff)
				cp = '?';
			break;
		}
		default:
			return NULL;
		}
		if (cp < 0x20 && cp != '\n' && cp != '\t')
			cp = '?';
		if (capacity)
			append_utf8(out, capacity, &used, cp);
	}
	if (*p != '"')
		return NULL;
	return p + 1;
}

static const char *skip_json_value(const char *p, unsigned depth)
{
	if (depth > 64)
		return NULL;
	p = skip_space(p);
	if (*p == '"')
		return skip_json_string(p);
	if (*p == '{') {
		++p;
		p = skip_space(p);
		if (*p == '}')
			return p + 1;
		while (*p) {
			p = skip_space(p);
			p = skip_json_string(p);
			if (!p)
				return NULL;
			p = skip_space(p);
			if (*p++ != ':')
				return NULL;
			p = skip_json_value(p, depth + 1);
			if (!p)
				return NULL;
			p = skip_space(p);
			if (*p == '}')
				return p + 1;
			if (*p++ != ',')
				return NULL;
		}
		return NULL;
	}
	if (*p == '[') {
		++p;
		p = skip_space(p);
		if (*p == ']')
			return p + 1;
		while (*p) {
			p = skip_json_value(p, depth + 1);
			if (!p)
				return NULL;
			p = skip_space(p);
			if (*p == ']')
				return p + 1;
			if (*p++ != ',')
				return NULL;
		}
		return NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' &&
	       *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
		++p;
	return p;
}

static int json_object_string(const char *object, const char *wanted,
			      char *out, size_t capacity)
{
	const char *p = skip_space(object);
	char key[128];
	if (*p++ != '{')
		return 0;
	p = skip_space(p);
	while (*p && *p != '}') {
		const char *next = decode_json_string(p, key, sizeof(key));
		if (!next)
			return 0;
		p = skip_space(next);
		if (*p++ != ':')
			return 0;
		p = skip_space(p);
		if (strcmp(key, wanted) == 0 && *p == '"')
			return decode_json_string(p, out, capacity) != NULL;
		p = skip_json_value(p, 1);
		if (!p)
			return 0;
		p = skip_space(p);
		if (*p == ',')
			p = skip_space(p + 1);
		else if (*p != '}')
			return 0;
	}
	return 0;
}

static int add_message(const char *sender, const char *text)
{
	if (message_count == MAX_MESSAGES) {
		memmove(messages, messages + 1, (MAX_MESSAGES - 1) * sizeof(messages[0]));
		--message_count;
	}
	snprintf(messages[message_count].sender, sizeof(messages[message_count].sender),
		 "%s", sender);
	snprintf(messages[message_count].text, sizeof(messages[message_count].text),
		 "%s", text);
	++message_count;
	return 1;
}

static int parse_messages(const char *json)
{
	const char *p = skip_space(json);
	message_count = 0;
	if (strncmp(p, "null", 4) == 0) {
		p = skip_space(p + 4);
		return *p == '\0';
	}
	if (*p++ != '{')
		return 0;
	p = skip_space(p);
	while (*p && *p != '}') {
		char key[128], sender[128] = "", text[MAX_TEXT + 1] = "";
		const char *next = decode_json_string(p, key, sizeof(key));
		if (!next)
			return 0;
		p = skip_space(next);
		if (*p++ != ':')
			return 0;
		p = skip_space(p);
		if (*p == '{') {
			if (json_object_string(p, "sender", sender, sizeof(sender)) &&
			    json_object_string(p, "text", text, sizeof(text)))
				add_message(sender, text);
		}
		p = skip_json_value(p, 0);
		if (!p)
			return 0;
		p = skip_space(p);
		if (*p == ',')
			p = skip_space(p + 1);
		else if (*p != '}')
			return 0;
	}
	if (*p != '}')
		return 0;
	return *skip_space(p + 1) == '\0';
}

static size_t http_write(void *contents, size_t size, size_t nmemb, void *user_data)
{
	HttpBuffer *buffer = (HttpBuffer *)user_data;
	size_t incoming = size * nmemb;
	char *resized;
	if (size != 0 && incoming / size != nmemb)
		return 0;
	if (buffer->length >= RESPONSE_LIMIT ||
	    incoming > RESPONSE_LIMIT - buffer->length - 1)
		return 0;
	if (buffer->length + incoming + 1 > buffer->capacity) {
		size_t next_capacity = buffer->capacity ? buffer->capacity : 4096;
		while (next_capacity < buffer->length + incoming + 1)
			next_capacity *= 2;
		resized = (char *)realloc(buffer->data, next_capacity);
		if (!resized)
			return 0;
		buffer->data = resized;
		buffer->capacity = next_capacity;
	}
	memcpy(buffer->data + buffer->length, contents, incoming);
	buffer->length += incoming;
	buffer->data[buffer->length] = '\0';
	return incoming;
}

static int http_request(const char *url, const char *post_body, char **response)
{
	CURL *curl;
	CURLcode result;
	long status_code = 0;
	struct curl_slist *headers = NULL;
	HttpBuffer buffer = {0, 0, 0};

	*response = NULL;
	curl = curl_easy_init();
	if (!curl) {
		snprintf(ui_status, sizeof(ui_status), "Could not create HTTPS request.");
		return 0;
	}
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_CAINFO, CA_FILE);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "SquadLink-PS3/1.0");
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, http_write);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
	if (post_body) {
		headers = curl_slist_append(headers, "Content-Type: application/json");
		if (!headers) {
			curl_easy_cleanup(curl);
			free(buffer.data);
			snprintf(ui_status, sizeof(ui_status), "Could not allocate HTTP headers.");
			return 0;
		}
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
		curl_easy_setopt(curl, CURLOPT_POST, 1L);
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_body);
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(post_body));
	}
	result = curl_easy_perform(curl);
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
	if (headers)
		curl_slist_free_all(headers);
	curl_easy_cleanup(curl);
	if (result != CURLE_OK || status_code < 200 || status_code >= 300) {
		snprintf(ui_status, sizeof(ui_status), "HTTPS failed: %s (HTTP %ld)",
			 result == CURLE_OK ? "server rejected request" : curl_easy_strerror(result),
			 status_code);
		free(buffer.data);
		return 0;
	}
	if (!buffer.data) {
		buffer.data = (char *)calloc(1, 1);
		if (!buffer.data) {
			snprintf(ui_status, sizeof(ui_status), "Not enough memory for HTTP response.");
			return 0;
		}
	}
	*response = buffer.data;
	return 1;
}

static int make_room_url(char *url, size_t capacity)
{
	CURL *curl = curl_easy_init();
	char *escaped_room;
	int written;
	if (!curl)
		return 0;
	escaped_room = curl_easy_escape(curl, room_code, (int)strlen(room_code));
	if (!escaped_room) {
		curl_easy_cleanup(curl);
		return 0;
	}
	written = snprintf(url, capacity,
			   FIREBASE_ROOT "/rooms/%s/messages.json?orderBy=%%22%%24key%%22&limitToLast=128",
			   escaped_room);
	curl_free(escaped_room);
	curl_easy_cleanup(curl);
	return written > 0 && (size_t)written < capacity;
}

static int refresh_messages(void)
{
	char url[1024];
	char *response = NULL;
	int ok;
	if (!make_room_url(url, sizeof(url))) {
		snprintf(ui_status, sizeof(ui_status), "Could not create room URL.");
		return 0;
	}
	snprintf(ui_status, sizeof(ui_status), "Loading messages...");
	ok = http_request(url, NULL, &response);
	if (!ok)
		return 0;
	if (!parse_messages(response)) {
		message_count = 0;
		snprintf(ui_status, sizeof(ui_status), "Invalid JSON response from Firebase.");
		free(response);
		return 0;
	}
	free(response);
	scroll_older = 0;
	snprintf(ui_status, sizeof(ui_status), "%lu messages loaded.",
		 (unsigned long)message_count);
	return 1;
}

static char *json_escape(const char *input)
{
	size_t i, length = strlen(input), used = 0;
	char *escaped = (char *)malloc(length * 6 + 1);
	if (!escaped)
		return NULL;
	for (i = 0; i < length; ++i) {
		unsigned char c = (unsigned char)input[i];
		switch (c) {
		case '"': escaped[used++] = '\\'; escaped[used++] = '"'; break;
		case '\\': escaped[used++] = '\\'; escaped[used++] = '\\'; break;
		case '\b': escaped[used++] = '\\'; escaped[used++] = 'b'; break;
		case '\f': escaped[used++] = '\\'; escaped[used++] = 'f'; break;
		case '\n': escaped[used++] = '\\'; escaped[used++] = 'n'; break;
		case '\r': escaped[used++] = '\\'; escaped[used++] = 'r'; break;
		case '\t': escaped[used++] = '\\'; escaped[used++] = 't'; break;
		default:
			if (c < 0x20) {
				static const char hex[] = "0123456789abcdef";
				escaped[used++] = '\\';
				escaped[used++] = 'u';
				escaped[used++] = '0';
				escaped[used++] = '0';
				escaped[used++] = hex[c >> 4];
				escaped[used++] = hex[c & 0xf];
			} else {
				escaped[used++] = (char)c;
			}
		}
	}
	escaped[used] = '\0';
	return escaped;
}

static int send_message(const char *text)
{
	char url[1024];
	char *escaped_user, *escaped_text, *body, *response = NULL;
	size_t body_size;
	int ok;

	if (!make_room_url(url, sizeof(url))) {
		snprintf(ui_status, sizeof(ui_status), "Could not create room URL.");
		return 0;
	}
	escaped_user = json_escape(user_name);
	escaped_text = json_escape(text);
	if (!escaped_user || !escaped_text) {
		free(escaped_user);
		free(escaped_text);
		snprintf(ui_status, sizeof(ui_status), "Not enough memory to encode message.");
		return 0;
	}
	body_size = strlen(escaped_user) + strlen(escaped_text) + 32;
	body = (char *)malloc(body_size);
	if (!body) {
		free(escaped_user);
		free(escaped_text);
		snprintf(ui_status, sizeof(ui_status), "Not enough memory to send message.");
		return 0;
	}
	snprintf(body, body_size, "{\"sender\":\"%s\",\"text\":\"%s\"}",
		 escaped_user, escaped_text);
	free(escaped_user);
	free(escaped_text);

	/* Firebase REST POST appends a child to rooms/<room>/messages. */
	{
		char post_url[1024];
		char *query = strchr(url, '?');
		if (query)
			*query = '\0';
		snprintf(post_url, sizeof(post_url), "%s", url);
		ok = http_request(post_url, body, &response);
	}
	free(body);
	free(response);
	if (!ok)
		return 0;
	snprintf(ui_status, sizeof(ui_status), "Message sent.");
	return refresh_messages();
}

static int valid_firebase_key(const char *value)
{
	size_t i, length = strlen(value);
	if (length == 0 || length > MAX_ROOM)
		return 0;
	for (i = 0; i < length; ++i) {
		if (value[i] == '.' || value[i] == '#' || value[i] == '$' ||
		    value[i] == '[' || value[i] == ']' || value[i] == '/')
			return 0;
	}
	return 1;
}

static void enter_room(void)
{
	char new_room[MAX_ROOM + 1] = "";
	char new_user[MAX_USER + 1] = "";
	if (!open_keyboard("Enter room code", room_code, new_room, sizeof(new_room)))
		return;
	if (!valid_firebase_key(new_room)) {
		snprintf(ui_status, sizeof(ui_status), "Room code contains invalid characters.");
		return;
	}
	if (!open_keyboard("Enter user name", user_name, new_user, sizeof(new_user)))
		return;
	if (!valid_firebase_key(new_user)) {
		snprintf(ui_status, sizeof(ui_status), "User name contains invalid characters.");
		return;
	}
	snprintf(room_code, sizeof(room_code), "%s", new_room);
	snprintf(user_name, sizeof(user_name), "%s", new_user);
	message_count = 0;
	in_room = 1;
	refresh_messages();
}

static int initialize_network(void)
{
	s32 state = NET_CTL_STATE_Disconnected;
	int i;
	if (netInitialize() != 0) {
		snprintf(ui_status, sizeof(ui_status), "netInitialize failed.");
		return 0;
	}
	network_initialized = 1;
	if (netCtlInit() != 0) {
		snprintf(ui_status, sizeof(ui_status), "netCtlInit failed.");
		return 0;
	}
	network_control_initialized = 1;
	snprintf(ui_status, sizeof(ui_status), "Waiting for network connection...");
	for (i = 0; i < 120; ++i) {
		if (netCtlGetState(&state) == 0 && state == NET_CTL_STATE_IPObtained)
			return 1;
		sysUtilCheckCallback();
		draw_scene();
		usleep(250000);
	}
	snprintf(ui_status, sizeof(ui_status), "Network is not connected.");
	return 0;
}

static int initialize_graphics(void)
{
	FILE *font_file;
	if (tiny3d_Init(1024 * 1024) != 0) {
		snprintf(ui_status, sizeof(ui_status), "Tiny3D initialization failed.");
		return 0;
	}
	ioPadInit(7);
	font_file = fopen(FONT_FILE, "rb");
	if (!font_file) {
		snprintf(ui_status, sizeof(ui_status), "Could not open installed font file.");
		return 0;
	}
	if (fread(font_bitmap, 1, sizeof(font_bitmap), font_file) != sizeof(font_bitmap)) {
		fclose(font_file);
		snprintf(ui_status, sizeof(ui_status), "Installed font file is incomplete.");
		return 0;
	}
	fclose(font_file);
	font_texture = tiny3d_AllocTexture(1024 * 1024);
	if (!font_texture) {
		snprintf(ui_status, sizeof(ui_status), "Could not allocate font texture.");
		return 0;
	}
	ResetFont();
	if (!AddFontFromBitmapArray(font_bitmap, (u8 *)font_texture,
				    0, 127, 8, 8, 1, BIT7_FIRST_PIXEL)) {
		snprintf(ui_status, sizeof(ui_status), "Could not initialize font renderer.");
		return 0;
	}
	return 1;
}

int main(int argc, char **argv)
{
	padInfo pad_info;
	padData pad_data;
	int was_cross = 0, was_square = 0, was_triangle = 0;
	int was_circle = 0, was_up = 0, was_down = 0;
	int curl_ready = 0;
	(void)argc;
	(void)argv;

	if (!initialize_graphics())
		return 1;
	if (sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_callback, NULL) != 0) {
		snprintf(ui_status, sizeof(ui_status), "Could not register system callbacks.");
		return 1;
	}
	if (sysMemContainerCreate(&osk_container, 4 * 1024 * 1024) != 0) {
		snprintf(ui_status, sizeof(ui_status), "Could not create keyboard memory.");
		running = 0;
	}
	if (running && initialize_network()) {
		if (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
			curl_ready = 1;
		} else {
			snprintf(ui_status, sizeof(ui_status), "libcurl initialization failed.");
		}
	}

	while (running) {
		int cross = 0, square = 0, triangle = 0, circle = 0, up = 0, down = 0;
		sysUtilCheckCallback();
		memset(&pad_info, 0, sizeof(pad_info));
		if (ioPadGetInfo(&pad_info) == 0 && pad_info.status[0] &&
		    ioPadGetData(0, &pad_data) == 0) {
			cross = pad_data.BTN_CROSS;
			square = pad_data.BTN_SQUARE;
			triangle = pad_data.BTN_TRIANGLE;
			circle = pad_data.BTN_CIRCLE;
			up = pad_data.BTN_UP;
			down = pad_data.BTN_DOWN;
		}
		if (cross && !was_cross && !in_room && curl_ready)
			enter_room();
		if (in_room && curl_ready) {
			if (square && !was_square) {
				char text[MAX_TEXT + 1] = "";
				if (open_keyboard("Type a message", "", text, sizeof(text)))
					send_message(text);
			}
			if (triangle && !was_triangle)
				refresh_messages();
			if (circle && !was_circle) {
				in_room = 0;
				message_count = 0;
				scroll_older = 0;
				snprintf(ui_status, sizeof(ui_status), "Press X to enter a room.");
			}
			if (up && !was_up && scroll_older < message_count - (message_count > VISIBLE_MESSAGES ? VISIBLE_MESSAGES : message_count))
				++scroll_older;
			if (down && !was_down && scroll_older > 0)
				--scroll_older;
		}
		was_cross = cross;
		was_square = square;
		was_triangle = triangle;
		was_circle = circle;
		was_up = up;
		was_down = down;
		draw_scene();
	}

	if (curl_ready)
		curl_global_cleanup();
	if (osk_container)
		sysMemContainerDestroy(osk_container);
	sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
	if (network_control_initialized)
		netCtlTerm();
	if (network_initialized)
		netDeinitialize();
	return 0;
}
