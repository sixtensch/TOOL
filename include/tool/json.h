#ifndef _TOOL_JSON_H
#define _TOOL_JSON_H

#include "basics.h"
#include "memory.h"
#include "text.h"



//~ JSON
//
// Reads RFC 8259 text into a tree, strictly: one value, nothing after it. Everything is copied into the allocator,
// nothing per value is freed, so give it an arena.
//
// Arena arena = {};
// ArenaInit(&arena, Allocator());
//
// const JsonValue* root = JsonParse(text, Allocator(&arena));
// if (root != nullptr)
// {
//     const JsonValue* name = JsonFind(root, S8("name"));
//     for (const JsonValue* item = JsonFind(root, S8("items"))->first; item != nullptr; item = item->next)
//         ...
// }
//
// ArenaDeInit(&arena);
//
// Writes compact JSON into a string builder (text.h), placing commas, and keys within objects, itself. A value's key
// is null ({}) in an array and at the top; a misplaced key, an end without its begin, or a second value at the top
// asserts. Strings are escaped; numbers that JSON can't hold (NaN, infinities) are written as null.
//
// JsonWriter writer = {};
// JsonWriterInit(&writer, &builder);
// JsonWriteObjectBegin(&writer, {});
// JsonWriteText(&writer, S8("name"), name);
// JsonWriteArrayBegin(&writer, S8("sizes"));
// JsonWriteU64(&writer, {}, 3);
// JsonWriteArrayEnd(&writer);
// JsonWriteObjectEnd(&writer);



//~ Definitions

// Deepest nesting JsonParse takes, and JsonWriter writes
#define TOOL_JSON_DEPTH_MAX 128



namespace Tool
{
	//- Types

	enum JsonType
	{
		JsonTypeNull,   // null
		JsonTypeBool,   // true or false, in 'boolean'
		JsonTypeNumber, // In 'number', and as written in 'text', which keeps what an f64 can't
		JsonTypeString, // Decoded, in 'text'
		JsonTypeArray,  // Elements from 'first', in order
		JsonTypeObject, // Members from 'first', in order, repeated keys kept
	};

	struct JsonValue
	{
		JsonType type;
		b8 boolean;
		f64 number;
		s8 text;

		s8 key;          // Within an object
		JsonValue* first; // Of an array or object
		JsonValue* next;  // Within an array or object
		u64 count;        // Children of an array or object
	};

	struct JsonWriter
	{
		StringBuilder* text;

		// Per open object or array, the top at 0: whether it's an object, and whether it holds a value yet
		b8 object[TOOL_JSON_DEPTH_MAX];
		b8 filled[TOOL_JSON_DEPTH_MAX];
		u32 depth;
	};



	//- Functions

	// The tree, or null with the reason and byte offset recorded
	const JsonValue* JsonParse(s8 text, MemoryAllocator allocator);

	// The first member named 'key'. Null if there's none, or 'object' is null or isn't an object.
	const JsonValue* JsonFind(const JsonValue* object, s8 key);

	// 'text' as the inside of a JSON string, without its quotes. UTF-8 passes through.
	s8 JsonEscape(s8 text, MemoryAllocator allocator);

	//~ Writing

	void JsonWriterInit(JsonWriter* writer, StringBuilder* text); // Writes after what 'text' holds

	void JsonWriteObjectBegin(JsonWriter* writer, s8 key);
	void JsonWriteObjectEnd(JsonWriter* writer);
	void JsonWriteArrayBegin(JsonWriter* writer, s8 key);
	void JsonWriteArrayEnd(JsonWriter* writer);

	void JsonWriteNull(JsonWriter* writer, s8 key);
	void JsonWriteBool(JsonWriter* writer, s8 key, b8 value);
	void JsonWriteI64(JsonWriter* writer, s8 key, i64 value);
	void JsonWriteU64(JsonWriter* writer, s8 key, u64 value); // Readers that hold numbers as f64 keep 53 bits of it
	void JsonWriteF64(JsonWriter* writer, s8 key, f64 value); // The shortest text that reads back the same
	void JsonWriteF32(JsonWriter* writer, s8 key, f32 value); // The shortest text that reads back the same f32
	void JsonWriteText(JsonWriter* writer, s8 key, s8 value); // A string, or null for a null 'value.str'
	void JsonWriteRaw(JsonWriter* writer, s8 key, s8 json);   // Text that is JSON already, as one value
}

#endif //_TOOL_JSON_H
