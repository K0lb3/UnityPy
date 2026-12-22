import pytest

import UnityPy
from UnityPy.streams import EndianBinaryWriter


def build_format_15_file(script_type_indexes):
    """Builds a serialized file of format 15 (Unity 5.2), laid out as SerializedFile.save writes it,
    with one MonoBehaviour per given script type index, all of the same type."""
    meta = EndianBinaryWriter(endian="<")
    meta.write_string_to_null("5.2.2p3")
    meta.write_int(5)  # target platform: StandaloneWindows
    meta.write_boolean(False)  # no type trees
    meta.write_int(1)  # one type, shared by all objects
    meta.write_int(-1)  # class ID: the first MonoBehaviour type
    meta.write_bytes(bytes(16))  # script ID
    meta.write_bytes(bytes(16))  # old type hash

    data = EndianBinaryWriter(endian="<")
    meta.write_int(len(script_type_indexes))
    for path_id, script_type_index in enumerate(script_type_indexes, 1):
        meta.align_stream()
        meta.write_long(path_id)
        meta.write_u_int(data.Position)
        object_data = bytes(12)  # m_GameObject, without m_Enabled and the rest
        meta.write_u_int(len(object_data))
        data.write_bytes(object_data)
        data.align_stream(8)
        meta.write_int(-1)  # type ID
        meta.write_u_short(114)  # class ID: MonoBehaviour
        meta.write_short(script_type_index)
        meta.write_byte(0)  # not stripped

    meta.write_int(len(script_type_indexes))  # scripts
    for script_path_id, _ in enumerate(script_type_indexes, 100):
        meta.write_int(0)
        meta.align_stream()
        meta.write_long(script_path_id)
    meta.write_int(0)  # no externals
    meta.write_string_to_null("")  # user information

    header_size = 20
    data_offset = header_size + meta.Length
    data_offset += (16 - data_offset % 16) % 16
    header = EndianBinaryWriter()
    for value in (meta.Length, data_offset + data.Length, 15, data_offset):
        header.write_u_int(value)
    header.write_bytes(bytes(4))  # little endian, then 3 reserved bytes
    return header.bytes + meta.bytes + bytes(data_offset - header_size - meta.Length) + data.bytes


@pytest.mark.xfail(strict=True, reason="all objects of a type get the script type index read last")
def test_save_keeps_the_script_type_index_of_each_object():
    original = build_format_15_file([0, 1])
    env = UnityPy.load(original)
    assert env.assets[0].save() == original
