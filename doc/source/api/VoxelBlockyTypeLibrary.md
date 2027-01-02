# VoxelBlockyTypeLibrary

Inherits: [VoxelBlockyLibraryBase](VoxelBlockyLibraryBase.md)

!!! warning
    This class is marked as experimental. It is subject to likely change or possible removal in future versions. Use at your own discretion.

## Properties: 


Type                                                                                              | Name                             | Default             
------------------------------------------------------------------------------------------------- | -------------------------------- | --------------------
[PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html)  | [_id_map_data](#i__id_map_data)  | PackedStringArray() 
[VoxelBlockyType[]](https://docs.godotengine.org/en/stable/classes/class_voxelblockytype[].html)  | [types](#i_types)                | []                  
<p></p>

## Methods: 


Return                                                                                            | Signature                                                                                                                                                                                                                                                                     
------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                              | [get_model_index_default](#i_get_model_index_default) ( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name ) const                                                                                                                  
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                              | [get_model_index_single_attribute](#i_get_model_index_single_attribute) ( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name, [Variant](https://docs.godotengine.org/en/stable/classes/class_variant.html) attrib_value ) const     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                              | [get_model_index_with_attributes](#i_get_model_index_with_attributes) ( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name, [Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html) attribs_dict ) const 
[VoxelBlockyType](VoxelBlockyType.md)                                                             | [get_type_from_name](#i_get_type_from_name) ( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name ) const                                                                                                                            
[Array](https://docs.godotengine.org/en/stable/classes/class_array.html)                          | [get_type_name_and_attributes_from_model_index](#i_get_type_name_and_attributes_from_model_index) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) model_index ) const                                                                                  
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                            | [load_id_map_from_json](#i_load_id_map_from_json) ( [String](https://docs.godotengine.org/en/stable/classes/class_string.html) json )                                                                                                                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                            | [load_id_map_from_string_array](#i_load_id_map_from_string_array) ( [PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html) str_array )                                                                                              
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)    | [rotate_buffer_90](#i_rotate_buffer_90) ( [VoxelBuffer](VoxelBuffer.md) buffer, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) turns, [ChannelId](VoxelBuffer.md#enumerations) channel=CHANNEL_TYPE (0) ) const                                         
[String](https://docs.godotengine.org/en/stable/classes/class_string.html)                        | [serialize_id_map_to_json](#i_serialize_id_map_to_json) ( ) const                                                                                                                                                                                                             
[PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html)  | [serialize_id_map_to_string_array](#i_serialize_id_map_to_string_array) ( ) const                                                                                                                                                                                             
<p></p>

## Property Descriptions

### [PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html)<span id="i__id_map_data"></span> **_id_map_data** = PackedStringArray()

*(This property has no documentation)*

### [VoxelBlockyType[]](https://docs.godotengine.org/en/stable/classes/class_voxelblockytype[].html)<span id="i_types"></span> **types** = []

*(This property has no documentation)*

## Method Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_model_index_default"></span> **get_model_index_default**( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name ) 

*(This method has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_model_index_single_attribute"></span> **get_model_index_single_attribute**( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name, [Variant](https://docs.godotengine.org/en/stable/classes/class_variant.html) attrib_value ) 

*(This method has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_model_index_with_attributes"></span> **get_model_index_with_attributes**( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name, [Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html) attribs_dict ) 

*(This method has no documentation)*

### [VoxelBlockyType](VoxelBlockyType.md)<span id="i_get_type_from_name"></span> **get_type_from_name**( [StringName](https://docs.godotengine.org/en/stable/classes/class_stringname.html) type_name ) 

*(This method has no documentation)*

### [Array](https://docs.godotengine.org/en/stable/classes/class_array.html)<span id="i_get_type_name_and_attributes_from_model_index"></span> **get_type_name_and_attributes_from_model_index**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) model_index ) 

*(This method has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_load_id_map_from_json"></span> **load_id_map_from_json**( [String](https://docs.godotengine.org/en/stable/classes/class_string.html) json ) 

*(This method has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_load_id_map_from_string_array"></span> **load_id_map_from_string_array**( [PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html) str_array ) 

*(This method has no documentation)*

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_rotate_buffer_90"></span> **rotate_buffer_90**( [VoxelBuffer](VoxelBuffer.md) buffer, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) turns, [ChannelId](VoxelBuffer.md#enumerations) channel=CHANNEL_TYPE (0) ) 

Turns a buffer around the vertical axis, with its metadata, and replaces the IDs in `channel` with those of the turned variants of their types. One turn is 90 degrees and brings +X to +Z, like [VoxelBuffer.rotate_90](VoxelBuffer.md#i_rotate_90) with [Vector3i.AXIS_Y](https://docs.godotengine.org/en/stable/classes/class_vector3i.html#class-vector3i-constant-AXIS-Y). Negative turns go in the other direction. The width and depth of the buffer are swapped with an odd number of turns. Four turns always give the same buffer again.

Returns the IDs that could not be mapped, in ascending order, each of them once. Their voxels are moved, but keep their ID, so they look as if they were not turned. These are:

- Variants of a type with a rotation attribute for which there is no turned one. Examples are up and down of [VoxelBlockyAttributeDirection](VoxelBlockyAttributeDirection.md): each of them exists only once, and its model would have to turn around itself. If that does not matter for a type, ignore its IDs.

- IDs that are not in the library.

- IDs whose turned ID does not fit into a channel of 8 bits.

An ID is only mapped if that is possible for each number of turns.

Types without a rotation attribute keep their ID and are not returned, even if their model does not look the same from all sides. The same is true for air, and for the vertical axis of [VoxelBlockyAttributeAxis](VoxelBlockyAttributeAxis.md), where only the line along which the model lies counts. If a type has several rotation attributes, only the one that also turns its models is used. Values of other attributes remain as they are, also if they mean a side, such as "connected to +X".

With a multiple of 4 turns, nothing happens and nothing is returned. Metadata is moved to the new positions, but what it contains does not change.

Prints an error and returns an empty array if `buffer` is null, or if the channel has more than 16 bits per voxel.

### [String](https://docs.godotengine.org/en/stable/classes/class_string.html)<span id="i_serialize_id_map_to_json"></span> **serialize_id_map_to_json**( ) 

*(This method has no documentation)*

### [PackedStringArray](https://docs.godotengine.org/en/stable/classes/class_packedstringarray.html)<span id="i_serialize_id_map_to_string_array"></span> **serialize_id_map_to_string_array**( ) 

*(This method has no documentation)*

_Generated on Jan 01, 2027_
