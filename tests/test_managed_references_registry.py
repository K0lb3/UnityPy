from types import SimpleNamespace

from UnityPy.classes import UnknownObject
from UnityPy.helpers.TypeTreeHelper import read_typetree, write_typetree
from UnityPy.helpers.TypeTreeNode import TypeTreeNode
from UnityPy.streams.EndianBinaryReader import EndianBinaryReader
from UnityPy.streams.EndianBinaryWriter import EndianBinaryWriter


def node(level, type_, name):
    return {"m_Level": level, "m_Type": type_, "m_Name": name, "m_MetaFlag": 0}


def make_assetsfile(ref_node):
    return SimpleNamespace(
        ref_types=[
            SimpleNamespace(
                m_ClassName="MyClass",
                m_NameSpace="MyNs",
                m_AssemblyName="MyAsm",
                node=ref_node,
            )
        ]
    )


def test_managed_references_registry_version_1():
    # #347
    registry_node = TypeTreeNode.from_list(
        [
            node(0, "ManagedReferencesRegistry", "references"),
            node(1, "int", "version"),
            node(1, "ReferencedObject", "00000000"),
            node(2, "ReferencedManagedType", "type"),
            node(3, "string", "class"),
            node(3, "string", "ns"),
            node(3, "string", "asm"),
            node(2, "ReferencedObjectData", "data"),
        ]
    )
    ref_node = TypeTreeNode.from_list([node(0, "MyClass", "data"), node(1, "int", "value"), node(1, "string", "label")])
    assetsfile = make_assetsfile(ref_node)

    writer = EndianBinaryWriter()
    writer.write_int(1)
    for value, label in [(42, "first"), (7, "second")]:
        writer.write_aligned_string("MyClass")
        writer.write_aligned_string("MyNs")
        writer.write_aligned_string("MyAsm")
        writer.write_int(value)
        writer.write_aligned_string(label)
    writer.write_aligned_string("Terminus")
    writer.write_aligned_string("UnityEngine.DMAT")
    writer.write_aligned_string("FAKE_ASM")
    data = writer.bytes

    obj = read_typetree(registry_node, EndianBinaryReader(data), byte_size=len(data), assetsfile=assetsfile)
    assert obj == {
        "version": 1,
        "00000000": [
            {"type": {"class": "MyClass", "ns": "MyNs", "asm": "MyAsm"}, "data": {"value": 42, "label": "first"}},
            {"type": {"class": "MyClass", "ns": "MyNs", "asm": "MyAsm"}, "data": {"value": 7, "label": "second"}},
        ],
    }

    out = EndianBinaryWriter()
    write_typetree(obj, registry_node, out, assetsfile=assetsfile)
    assert out.bytes == data

    # object mode: same UnknownObject the generic class path produced,
    # on both the boost and the python backend
    for kwargs in ({"byte_size": len(data)}, {"check_read": False}):
        obj2 = read_typetree(registry_node, EndianBinaryReader(data), as_dict=False, assetsfile=assetsfile, **kwargs)
        assert isinstance(obj2, UnknownObject)
        assert obj2.version == 1
        assert len(obj2.x00000000) == 2
        # an object-mode registry writes back unchanged
        first = obj2.x00000000[0]
        assert getattr(first["type"], "class") == "MyClass"
        assert first["data"].value == 42
        assert first["data"].label == "first"
        out2 = EndianBinaryWriter()
        write_typetree(obj2, registry_node, out2, assetsfile=assetsfile)
        assert out2.bytes == data


def test_managed_references_registry_version_2():
    registry_node = TypeTreeNode.from_list(
        [
            node(0, "ManagedReferencesRegistry", "references"),
            node(1, "int", "version"),
            node(1, "vector", "RefIds"),
            node(2, "Array", "Array"),
            node(3, "int", "size"),
            node(3, "ReferencedObject", "data"),
            node(4, "long long", "rid"),
            node(4, "ReferencedManagedType", "type"),
            node(5, "string", "class"),
            node(5, "string", "ns"),
            node(5, "string", "asm"),
            node(4, "ReferencedObjectData", "data"),
        ]
    )
    ref_node = TypeTreeNode.from_list([node(0, "MyClass", "data"), node(1, "int", "value")])
    assetsfile = make_assetsfile(ref_node)

    writer = EndianBinaryWriter()
    writer.write_int(2)
    writer.write_int(1)
    writer.write_long(3)
    writer.write_aligned_string("MyClass")
    writer.write_aligned_string("MyNs")
    writer.write_aligned_string("MyAsm")
    writer.write_int(99)
    data = writer.bytes

    obj = read_typetree(registry_node, EndianBinaryReader(data), byte_size=len(data), assetsfile=assetsfile)
    assert obj == {
        "version": 2,
        "RefIds": [{"rid": 3, "type": {"class": "MyClass", "ns": "MyNs", "asm": "MyAsm"}, "data": {"value": 99}}],
    }

    # object mode: version 2 also stays an UnknownObject, as before,
    # on both the boost and the python backend
    for kwargs in ({"byte_size": len(data)}, {"check_read": False}):
        obj2 = read_typetree(registry_node, EndianBinaryReader(data), as_dict=False, assetsfile=assetsfile, **kwargs)
        assert isinstance(obj2, UnknownObject)
        assert obj2.version == 2
        assert len(obj2.RefIds) == 1
        # an object-mode registry writes back unchanged;
        # the item is a dict from the python backend and
        # an UnknownObject from the boost backend
        item = obj2.RefIds[0]
        if isinstance(item, dict):
            rid, ref_type, ref_data = item["rid"], item["type"], item["data"]
        else:
            rid, ref_type, ref_data = item.rid, item.type, item.data
        assert rid == 3
        assert getattr(ref_type, "class") == "MyClass"
        assert ref_data.value == 99
        out2 = EndianBinaryWriter()
        write_typetree(obj2, registry_node, out2, assetsfile=assetsfile)
        assert out2.bytes == data
