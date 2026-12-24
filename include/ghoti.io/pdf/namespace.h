/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io PDF.
 *
 * Ghoti.io PDF is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3 as published by
 * the Free Software Foundation.
 *
 * Ghoti.io PDF is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file namespace.h
 *
 * Maps every public name of this library into its version namespace.
 *
 * Kept in one file rather than beside each declaration: a type rename has to be
 * in effect before any struct tag that uses the name.
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GPDF_NAMESPACE_H
#define GHOTI_IO_GPDF_NAMESPACE_H

#include <ghoti.io/pdf/libver.h>

/// @cond HIDDEN_SYMBOLS

/* Public types. GCU_* names are cutil's, and cutil has already renamed them. */
#define GPDF_Destination GHOTIIO_PDF(GPDF_Destination)
#define GPDF_DestinationKind GHOTIIO_PDF(GPDF_DestinationKind)
#define GPDF_Layer GHOTIIO_PDF(GPDF_Layer)
#define GPDF_LayerEvent GHOTIIO_PDF(GPDF_LayerEvent)
#define GPDF_OutlineItem GHOTIIO_PDF(GPDF_OutlineItem)
#define GPDF_Page GHOTIIO_PDF(GPDF_Page)
#define GPDF_Rect GHOTIIO_PDF(GPDF_Rect)
#define gpdf_text_decode GHOTIIO_PDF(gpdf_text_decode)
#define gpdf_doc_page_count GHOTIIO_PDF(gpdf_doc_page_count)
#define gpdf_doc_page GHOTIIO_PDF(gpdf_doc_page)
#define gpdf_doc_page_index GHOTIIO_PDF(gpdf_doc_page_index)
#define gpdf_doc_page_label GHOTIIO_PDF(gpdf_doc_page_label)
#define gpdf_doc_destination GHOTIIO_PDF(gpdf_doc_destination)
#define gpdf_doc_named_count GHOTIIO_PDF(gpdf_doc_named_count)
#define gpdf_doc_named_destination GHOTIIO_PDF(gpdf_doc_named_destination)
#define gpdf_doc_outline_count GHOTIIO_PDF(gpdf_doc_outline_count)
#define gpdf_doc_outline_item GHOTIIO_PDF(gpdf_doc_outline_item)
#define gpdf_doc_layer_count GHOTIIO_PDF(gpdf_doc_layer_count)
#define gpdf_doc_layer GHOTIIO_PDF(gpdf_doc_layer)
#define gpdf_doc_layer_set GHOTIIO_PDF(gpdf_doc_layer_set)
#define gpdf_doc_layers_apply GHOTIIO_PDF(gpdf_doc_layers_apply)
#define gpdf_doc_content_visible GHOTIIO_PDF(gpdf_doc_content_visible)
#define gpdf_doc_features GHOTIIO_PDF(gpdf_doc_features)
#define gpdf_doc_features_free GHOTIIO_PDF(gpdf_doc_features_free)
#define gpdf_grow GHOTIIO_PDF(gpdf_grow)
#define gpdf_doc_catalog GHOTIIO_PDF(gpdf_doc_catalog)
#define gpdf_doc_entry_of GHOTIIO_PDF(gpdf_doc_entry_of)
#define gpdf_doc_item GHOTIIO_PDF(gpdf_doc_item)
#define gpdf_doc_text GHOTIIO_PDF(gpdf_doc_text)
#define gpdf_visited_start GHOTIIO_PDF(gpdf_visited_start)
#define gpdf_visited_end GHOTIIO_PDF(gpdf_visited_end)
#define gpdf_visited GHOTIIO_PDF(gpdf_visited)
#define gpdf_doc_fault GHOTIIO_PDF(gpdf_doc_fault)
#define gpdf_doc_tree GHOTIIO_PDF(gpdf_doc_tree)
#define gpdf_doc_reach GHOTIIO_PDF(gpdf_doc_reach)
#define GPDF_Allocator GHOTIIO_PDF(GPDF_Allocator)
#define GPDF_Arena GHOTIIO_PDF(GPDF_Arena)
#define GPDF_DecodeOptions GHOTIIO_PDF(GPDF_DecodeOptions)
#define GPDF_Decoded GHOTIIO_PDF(GPDF_Decoded)
#define GPDF_Diagnostic GHOTIIO_PDF(GPDF_Diagnostic)
#define GPDF_DiagnosticCode GHOTIIO_PDF(GPDF_DiagnosticCode)
#define GPDF_Diagnostics GHOTIIO_PDF(GPDF_Diagnostics)
#define GPDF_ImageFilter GHOTIIO_PDF(GPDF_ImageFilter)
#define GPDF_LengthResolver GHOTIIO_PDF(GPDF_LengthResolver)
#define GPDF_Limits GHOTIIO_PDF(GPDF_Limits)
#define GPDF_Object GHOTIIO_PDF(GPDF_Object)
#define GPDF_ObjectResolver GHOTIIO_PDF(GPDF_ObjectResolver)
#define GPDF_ObjectType GHOTIIO_PDF(GPDF_ObjectType)
#define GPDF_ParseOptions GHOTIIO_PDF(GPDF_ParseOptions)
#define GPDF_Parsed GHOTIIO_PDF(GPDF_Parsed)
#define GPDF_Ref GHOTIIO_PDF(GPDF_Ref)
#define GPDF_Result GHOTIIO_PDF(GPDF_Result)

/* Public functions. */
#define gpdf_allocator_default GHOTIIO_PDF(gpdf_allocator_default)
#define gpdf_arena_alloc GHOTIIO_PDF(gpdf_arena_alloc)
#define gpdf_arena_allocator GHOTIIO_PDF(gpdf_arena_allocator)
#define gpdf_arena_bytes GHOTIIO_PDF(gpdf_arena_bytes)
#define gpdf_arena_create GHOTIIO_PDF(gpdf_arena_create)
#define gpdf_arena_destroy GHOTIIO_PDF(gpdf_arena_destroy)
#define gpdf_array_count GHOTIIO_PDF(gpdf_array_count)
#define gpdf_array_get GHOTIIO_PDF(gpdf_array_get)
#define gpdf_buffer_append GHOTIIO_PDF(gpdf_buffer_append)
#define gpdf_buffer_reserve GHOTIIO_PDF(gpdf_buffer_reserve)
#define gpdf_bytes_compare GHOTIIO_PDF(gpdf_bytes_compare)
#define gpdf_decode_ascii85 GHOTIIO_PDF(gpdf_decode_ascii85)
#define gpdf_decode_ascii_hex GHOTIIO_PDF(gpdf_decode_ascii_hex)
#define gpdf_decode_flate GHOTIIO_PDF(gpdf_decode_flate)
#define gpdf_decode_lzw GHOTIIO_PDF(gpdf_decode_lzw)
#define gpdf_decode_run_length GHOTIIO_PDF(gpdf_decode_run_length)
#define GPDF_Encoding GHOTIIO_PDF(GPDF_Encoding)
#define GPDF_SaveOptions GHOTIIO_PDF(GPDF_SaveOptions)
#define GPDF_Structure GHOTIIO_PDF(GPDF_Structure)
#define GPDF_Write GHOTIIO_PDF(GPDF_Write)
#define gpdf_doc_save GHOTIIO_PDF(gpdf_doc_save)
#define gpdf_doc_save_to_memory GHOTIIO_PDF(gpdf_doc_save_to_memory)
#define gpdf_doc_slot GHOTIIO_PDF(gpdf_doc_slot)
#define gpdf_doc_named GHOTIIO_PDF(gpdf_doc_named)
#define gpdf_object_copy GHOTIIO_PDF(gpdf_object_copy)
#define gpdf_doc_set GHOTIIO_PDF(gpdf_doc_set)
#define gpdf_doc_add GHOTIIO_PDF(gpdf_doc_add)
#define gpdf_doc_delete GHOTIIO_PDF(gpdf_doc_delete)
#define gpdf_doc_set_info GHOTIIO_PDF(gpdf_doc_set_info)
#define gpdf_doc_is_changed GHOTIIO_PDF(gpdf_doc_is_changed)
#define gpdf_encode GHOTIIO_PDF(gpdf_encode)
#define gpdf_encode_png_predictor GHOTIIO_PDF(gpdf_encode_png_predictor)
#define gpdf_predict_png GHOTIIO_PDF(gpdf_predict_png)
#define gpdf_text_append GHOTIIO_PDF(gpdf_text_append)
#define gpdf_write_object GHOTIIO_PDF(gpdf_write_object)
#define gpdf_Text GHOTIIO_PDF(gpdf_Text)
#define gpdf_decoded_clear GHOTIIO_PDF(gpdf_decoded_clear)
#define gpdf_diagnostic_string GHOTIIO_PDF(gpdf_diagnostic_string)
#define gpdf_diagnostics_add GHOTIIO_PDF(gpdf_diagnostics_add)
#define gpdf_diagnostics_count GHOTIIO_PDF(gpdf_diagnostics_count)
#define gpdf_diagnostics_create GHOTIIO_PDF(gpdf_diagnostics_create)
#define gpdf_diagnostics_destroy GHOTIIO_PDF(gpdf_diagnostics_destroy)
#define gpdf_diagnostics_dropped GHOTIIO_PDF(gpdf_diagnostics_dropped)
#define gpdf_diagnostics_get GHOTIIO_PDF(gpdf_diagnostics_get)
#define gpdf_dictionary_count GHOTIIO_PDF(gpdf_dictionary_count)
#define gpdf_dictionary_find GHOTIIO_PDF(gpdf_dictionary_find)
#define gpdf_dictionary_find_bytes GHOTIIO_PDF(gpdf_dictionary_find_bytes)
#define gpdf_dictionary_key GHOTIIO_PDF(gpdf_dictionary_key)
#define gpdf_dictionary_value GHOTIIO_PDF(gpdf_dictionary_value)
#define gpdf_indirect_object_parse GHOTIIO_PDF(gpdf_indirect_object_parse)
#define gpdf_is_regular GHOTIIO_PDF(gpdf_is_regular)
#define gpdf_is_space GHOTIIO_PDF(gpdf_is_space)
#define gpdf_lex GHOTIIO_PDF(gpdf_lex)
#define gpdf_lexer_clear GHOTIIO_PDF(gpdf_lexer_clear)
#define gpdf_lexer_init GHOTIIO_PDF(gpdf_lexer_init)
#define gpdf_lexer_skip GHOTIIO_PDF(gpdf_lexer_skip)
#define gpdf_limits_default GHOTIIO_PDF(gpdf_limits_default)
#define gpdf_object_boolean GHOTIIO_PDF(gpdf_object_boolean)
#define gpdf_object_digest GHOTIIO_PDF(gpdf_object_digest)
#define gpdf_object_dump GHOTIIO_PDF(gpdf_object_dump)
#define gpdf_object_integer GHOTIIO_PDF(gpdf_object_integer)
#define gpdf_object_name GHOTIIO_PDF(gpdf_object_name)
#define gpdf_object_new_array GHOTIIO_PDF(gpdf_object_new_array)
#define gpdf_object_new_boolean GHOTIIO_PDF(gpdf_object_new_boolean)
#define gpdf_object_new_dictionary GHOTIIO_PDF(gpdf_object_new_dictionary)
#define gpdf_object_new_integer GHOTIIO_PDF(gpdf_object_new_integer)
#define gpdf_object_new_name GHOTIIO_PDF(gpdf_object_new_name)
#define gpdf_object_new_null GHOTIIO_PDF(gpdf_object_new_null)
#define gpdf_object_new_real GHOTIIO_PDF(gpdf_object_new_real)
#define gpdf_object_new_reference GHOTIIO_PDF(gpdf_object_new_reference)
#define gpdf_object_new_stream GHOTIIO_PDF(gpdf_object_new_stream)
#define gpdf_object_new_string GHOTIIO_PDF(gpdf_object_new_string)
#define gpdf_object_number GHOTIIO_PDF(gpdf_object_number)
#define gpdf_object_parse GHOTIIO_PDF(gpdf_object_parse)
#define gpdf_object_reference GHOTIIO_PDF(gpdf_object_reference)
#define gpdf_object_string GHOTIIO_PDF(gpdf_object_string)
#define gpdf_object_type GHOTIIO_PDF(gpdf_object_type)
#define gpdf_result_string GHOTIIO_PDF(gpdf_result_string)
#define gpdf_stream_data GHOTIIO_PDF(gpdf_stream_data)
#define gpdf_stream_decode GHOTIIO_PDF(gpdf_stream_decode)
#define gpdf_stream_dictionary GHOTIIO_PDF(gpdf_stream_dictionary)
#define gpdf_token_is GHOTIIO_PDF(gpdf_token_is)
#define gpdf_unpredict GHOTIIO_PDF(gpdf_unpredict)
#define gpdf_version_number GHOTIIO_PDF(gpdf_version_number)
#define gpdf_version_string GHOTIIO_PDF(gpdf_version_string)

/// @endcond

#define GPDF_Source GHOTIIO_PDF(GPDF_Source)
#define GPDF_ReadAt GHOTIIO_PDF(GPDF_ReadAt)
#define GPDF_Doc GHOTIIO_PDF(GPDF_Doc)
#define GPDF_LoadOptions GHOTIIO_PDF(GPDF_LoadOptions)
#define GPDF_EntryKind GHOTIIO_PDF(GPDF_EntryKind)
#define GPDF_Entry GHOTIIO_PDF(GPDF_Entry)
#define gpdf_source_create_memory GHOTIIO_PDF(gpdf_source_create_memory)
#define gpdf_source_create_callbacks GHOTIIO_PDF(gpdf_source_create_callbacks)
#define gpdf_source_size GHOTIIO_PDF(gpdf_source_size)
#define gpdf_source_destroy GHOTIIO_PDF(gpdf_source_destroy)
#define gpdf_source_view GHOTIIO_PDF(gpdf_source_view)
#define gpdf_view_release GHOTIIO_PDF(gpdf_view_release)
#define gpdf_View GHOTIIO_PDF(gpdf_View)
#define gpdf_Slot GHOTIIO_PDF(gpdf_Slot)
#define gpdf_ObjectStream GHOTIIO_PDF(gpdf_ObjectStream)
#define gpdf_doc_load GHOTIIO_PDF(gpdf_doc_load)
#define gpdf_doc_free GHOTIIO_PDF(gpdf_doc_free)
#define gpdf_doc_diagnostics GHOTIIO_PDF(gpdf_doc_diagnostics)
#define gpdf_doc_header_version GHOTIIO_PDF(gpdf_doc_header_version)
#define gpdf_doc_trailer GHOTIIO_PDF(gpdf_doc_trailer)
#define gpdf_doc_is_encrypted GHOTIIO_PDF(gpdf_doc_is_encrypted)
#define gpdf_doc_is_repaired GHOTIIO_PDF(gpdf_doc_is_repaired)
#define gpdf_doc_object_limit GHOTIIO_PDF(gpdf_doc_object_limit)
#define gpdf_doc_entry GHOTIIO_PDF(gpdf_doc_entry)
#define gpdf_doc_resolve GHOTIIO_PDF(gpdf_doc_resolve)
#define gpdf_doc_get GHOTIIO_PDF(gpdf_doc_get)
#define gpdf_doc_dictionary_get GHOTIIO_PDF(gpdf_doc_dictionary_get)
#define gpdf_doc_stream_decode GHOTIIO_PDF(gpdf_doc_stream_decode)
#define gpdf_doc_cached_bytes GHOTIIO_PDF(gpdf_doc_cached_bytes)
#define gpdf_doc_trim GHOTIIO_PDF(gpdf_doc_trim)
#define gpdf_doc_refuse GHOTIIO_PDF(gpdf_doc_refuse)
#define gpdf_doc_parse_at GHOTIIO_PDF(gpdf_doc_parse_at)
#define gpdf_doc_index_stream GHOTIIO_PDF(gpdf_doc_index_stream)
#define gpdf_doc_free_stream GHOTIIO_PDF(gpdf_doc_free_stream)
#define gpdf_doc_scan GHOTIIO_PDF(gpdf_doc_scan)
#define gpdf_doc_rebuild GHOTIIO_PDF(gpdf_doc_rebuild)
#define gpdf_parse_flagged GHOTIIO_PDF(gpdf_parse_flagged)
#define gpdf_doc_read_xref GHOTIIO_PDF(gpdf_doc_read_xref)

#endif // GHOTI_IO_GPDF_NAMESPACE_H
