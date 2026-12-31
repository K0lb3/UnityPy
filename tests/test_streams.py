from io import BytesIO

import pytest

from UnityPy.streams import EndianBinaryReader, EndianBinaryWriter


@pytest.mark.parametrize("source", [bytes, BytesIO])
@pytest.mark.parametrize("text", ["", "abc"])
def test_aligned_string_after_byte(source, text):
    writer = EndianBinaryWriter()
    writer.write_byte(1)
    writer.write_aligned_string(text)
    writer.write_int(42)

    reader = EndianBinaryReader(source(writer.bytes))
    assert reader.read_byte() == 1
    assert reader.read_aligned_string() == text
    assert reader.read_int() == 42
