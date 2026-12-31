#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <type_traits>
#include <string>
#include <regex>

#include "swap.hpp"
#include "TypeTreeHelper.hpp"

// TypeTreeReader - impl

typedef struct Reader
{
    uint8_t *ptr;
    uint8_t *end;
    uint8_t *start;
} ReaderT;

typedef struct TypeTreeReaderConfig
{
    bool as_dict;
    PyObject *classes;
    PyObject *assetfile;
    bool has_registry;
} TypeTreeReaderConfigT;

static PyObject *s_annotationlib_get_annotations = nullptr;

static PyObject *get_annotations_3_8(PyObject *clz)
{
    return PyObject_GetAttrString(clz, "__annotations__");
}

static PyObject *get_annotations_3_14(PyObject *clz)
{
    return PyObject_CallFunctionObjArgs(s_annotationlib_get_annotations, clz, nullptr);
}

static PyObject *(*get_annotations)(PyObject *) = get_annotations_3_8;

static int prepare_get_annotations(PyObject *m)
{
    get_annotations = get_annotations_3_8;
    s_annotationlib_get_annotations = nullptr;

    PyObject *annotationlib = PyImport_ImportModule("annotationlib");
    if (annotationlib == nullptr) {
        // Expected on Python < 3.14; clear ImportError so fallback is clean.
        PyErr_Clear();
        return 0;
    }

    PyObject *fn = PyObject_GetAttrString(annotationlib, "get_annotations");
    Py_DECREF(annotationlib);
    if (fn == nullptr) {
        PyErr_Clear();
        return 0;
    }

    // Keep one owned reference for C++ calls, and transfer a second reference to the module dict.
    Py_INCREF(fn);
    if (PyModule_AddObject(m, "_get_annotations", fn) < 0) {
        Py_DECREF(fn); // undo the extra INCREF; caller's ref on fn still needs cleanup
        Py_DECREF(fn);
        return -1;
    }

    s_annotationlib_get_annotations = fn;
    get_annotations = get_annotations_3_14;
    return 0;
}

std::string clean_name(const std::string &name)
{
    // # keep in sync with TypeTreeNode.py
    std::string cleaned_name = name;
    if (cleaned_name.empty())
    {
        return cleaned_name;
    }

    // Remove "(int&)" prefix
    if (cleaned_name.substr(0, 6) == "(int&)")
    {
        cleaned_name = cleaned_name.substr(6);
    }

    // Remove certain characters
    cleaned_name = std::regex_replace(cleaned_name, std::regex("[\\?\\*]"), "");

    // Replace certain characters with "_"
    cleaned_name = std::regex_replace(cleaned_name, std::regex("[ \\.:\\-\\[\\]]"), "_");

    // Append "_" if the name is "pass" or "from"
    if (cleaned_name == "pass" || cleaned_name == "from")
    {
        cleaned_name += "_";
    }

    // Prefix with "x" if the name starts with a digit
    if (!cleaned_name.empty() && isdigit(cleaned_name[0]))
    {
        cleaned_name = "x" + cleaned_name;
    }

    return cleaned_name;
}

inline void align4(ReaderT *reader)
{
    size_t offset = (size_t)reader->ptr - (size_t)reader->start;
    size_t aligned_offset = (offset + 4 - 1) & ~(4 - 1);
    reader->ptr = reader->start + aligned_offset;
}

inline PyObject *read_bool(ReaderT *reader)
{
    if (reader->ptr + 1 > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_bool out of bounds");
        return nullptr;
    }
    PyObject *value = *reader->ptr++ ? Py_True : Py_False;
    Py_INCREF(value);
    return value;
}

inline PyObject *read_bool_array(ReaderT *reader, int32_t count)
{
    if (reader->ptr + count > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_bool_array out of bounds");
        return nullptr;
    }
    PyObject *list = PyList_New(count);
    for (auto i = 0; i < count; i++)
    {
        PyObject *value = *reader->ptr++ ? Py_True : Py_False;
        Py_INCREF(value);
        PyList_SetItem(list, i, value);
    }
    return list;
}

inline PyObject *read_u8(ReaderT *reader)
{
    if (reader->ptr + 1 > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_u8 out of bounds");
        return nullptr;
    }
    return PyLong_FromUnsignedLong(*reader->ptr++);
}

inline PyObject *read_u8_array(ReaderT *reader, int32_t count)
{
    if (reader->ptr + count > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_u8_array out of bounds");
        return nullptr;
    }
    PyObject *list = PyList_New(count);
    for (auto i = 0; i < count; i++)
    {
        PyList_SetItem(list, i, PyLong_FromUnsignedLong(*reader->ptr++));
    }
    return list;
}

inline PyObject *read_s8(ReaderT *reader)
{
    if (reader->ptr + 1 > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_s8 out of bounds");
        return nullptr;
    }
    return PyLong_FromLong((int8_t)*reader->ptr++);
}

inline PyObject *read_s8_array(ReaderT *reader, int32_t count)
{
    if (reader->ptr + count > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_s8_array out of bounds");
        return nullptr;
    }
    PyObject *list = PyList_New(count);
    int8_t *ptr = (int8_t *)reader->ptr;
    for (auto i = 0; i < count; i++)
    {
        PyList_SetItem(list, i, PyLong_FromLong(*ptr++));
    }
    reader->ptr = (uint8_t *)ptr;
    return list;
}

template <typename T, bool swap>
inline PyObject *read_num(ReaderT *reader)
{
    static_assert(std::is_integral<T>::value || std::is_floating_point<T>::value, "Unsupported type for read_num");

    if (reader->ptr + sizeof(T) > reader->end)
    {
        std::string error_msg = "read_" + std::string(typeid(T).name()) + " out of bounds";
        PyErr_SetString(PyExc_EOFError, error_msg.c_str());
        return nullptr;
    }
    T value = *(T *)reader->ptr;
    if constexpr (swap)
    {
        swap_any_inplace(&value);
    }
    reader->ptr += sizeof(T);
    if constexpr (std::is_floating_point<T>::value)
    {
        return PyFloat_FromDouble(value);
    }
    else if constexpr (std::is_signed<T>::value)
    {
        if constexpr (std::is_same<T, int64_t>::value)
        {
            return PyLong_FromLongLong(value);
        }
        else
        {
            return PyLong_FromLong((int32_t)value);
        }
    }
    else if constexpr (std::is_unsigned<T>::value)
    {
        if constexpr (std::is_same<T, uint64_t>::value)
        {
            return PyLong_FromUnsignedLongLong(value);
        }
        else
        {
            return PyLong_FromUnsignedLong((uint32_t)value);
        }
    }
    else
    {
        std::string error_msg = "Unsupported type for read_num: " + std::string(typeid(T).name());
        PyErr_SetString(PyExc_TypeError, error_msg.c_str());
        return nullptr;
    }
}

template <typename T, bool swap>
inline PyObject *read_num_array(ReaderT *reader, int32_t count)
{
    static_assert(std::is_integral<T>::value || std::is_floating_point<T>::value, "Unsupported type for read_num_array");

    if (reader->ptr + sizeof(T) * count > reader->end)
    {
        std::string error_msg = "read_" + std::string(typeid(T).name()) + "_array out of bounds";
        PyErr_SetString(PyExc_EOFError, error_msg.c_str());
        return nullptr;
    }
    PyObject *list = PyList_New(count);
    T *ptr = (T *)reader->ptr;
    for (auto i = 0; i < count; i++)
    {
        T value = *ptr++;
        if constexpr (swap)
        {
            swap_any_inplace(&value);
        }
        PyObject *item;
        if constexpr (std::is_floating_point<T>::value)
        {
            item = PyFloat_FromDouble(value);
        }
        else if constexpr (std::is_signed<T>::value)
        {
            if constexpr (std::is_same<T, int64_t>::value)
            {
                item = PyLong_FromLongLong(value);
            }
            else
            {
                item = PyLong_FromLong((int32_t)value);
            }
        }
        else if constexpr (std::is_unsigned<T>::value)
        {
            if constexpr (std::is_same<T, uint64_t>::value)
            {
                item = PyLong_FromUnsignedLongLong(value);
            }
            else
            {
                item = PyLong_FromUnsignedLong((uint32_t)value);
            }
        }
        else
        {
            Py_DECREF(list);
            std::string error_msg = "Unsupported type for read_num_array: " + std::string(typeid(T).name());
            PyErr_SetString(PyExc_TypeError, error_msg.c_str());
            return nullptr;
        }
        PyList_SetItem(list, i, item);
    }
    reader->ptr = (uint8_t *)ptr;
    return list;
}

template <bool swap>
inline bool _read_length(ReaderT *reader, int32_t *length)
{
    if (reader->ptr + sizeof(int32_t) > reader->end)
    {
        PyErr_SetString(PyExc_EOFError, "read_length out of bounds");
        return false;
    }
    *length = *(int32_t *)reader->ptr;
    if constexpr (swap)
    {
        swap_any_inplace(length);
    }
    if (*length < 0)
    {
        PyErr_SetString(PyExc_ValueError, "Negative length read from TypeTree");
        return false;
    }
    reader->ptr += sizeof(int32_t);
    return true;
}

template <bool swap>
inline PyObject *read_str(ReaderT *reader)
{
    int32_t length;
    if (!_read_length<swap>(reader, &length))
    {
        return nullptr;
    }
    if (reader->ptr + length > reader->end)
    {
        PyErr_SetString(PyExc_EOFError, "read_str out of bounds");
        return nullptr;
    }
    PyObject *py_str = PyUnicode_DecodeUTF8((char *)reader->ptr, length, "surrogateescape");
    reader->ptr += length;
    align4(reader);
    return py_str;
}

template <bool swap>
inline PyObject *read_bytes(ReaderT *reader)
{
    int32_t length;
    if (!_read_length<swap>(reader, &length))
    {
        return nullptr;
    }
    if (reader->ptr + length > reader->end)
    {
        PyErr_SetString(PyExc_ValueError, "read_bytes out of bounds");
        return nullptr;
    }
    PyObject *bytes = PyBytes_FromStringAndSize((char *)reader->ptr, length);
    reader->ptr += length;
    return bytes;
}

template <bool swap>
inline PyObject *read_pair(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    if (PyList_Size(node->m_Children) != 2)
    {
        PyErr_SetString(PyExc_ValueError, "Pair node must have 2 children");
        return nullptr;
    }

    PyObject *first = read_typetree_value<swap>(reader, (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, 0), config);
    if (first == nullptr)
    {
        return nullptr;
    }
    PyObject *second = read_typetree_value<swap>(reader, (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, 1), config);
    if (second == nullptr)
    {
        Py_DECREF(first);
        return nullptr;
    }
    // PyTuple_Pack creates two strong references
    PyObject *pair = PyTuple_Pack(2, first, second);
    // so we need to decref both values here to bring their ref count back to 1
    Py_DECREF(first);
    Py_DECREF(second);
    return pair;
}

template <bool swap>
inline PyObject *read_pair_array(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config, int32_t count)
{
    if (PyList_Size(node->m_Children) != 2)
    {
        PyErr_SetString(PyExc_ValueError, "Pair node must have 2 children");
        return nullptr;
    }

    TypeTreeNodeObject *first_child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, 0);
    TypeTreeNodeObject *second_child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, 1);

    PyObject *list = PyList_New(count);
    if (list == nullptr)
    {
        return nullptr;
    }
    for (auto i = 0; i < count; i++)
    {
        PyObject *first = read_typetree_value<swap>(reader, first_child, config);
        if (first == nullptr)
        {
            Py_DECREF(list);
            return nullptr;
        }
        PyObject *second = read_typetree_value<swap>(reader, second_child, config);
        if (second == nullptr)
        {
            Py_DECREF(first);
            Py_DECREF(list);
            return nullptr;
        }
        PyList_SetItem(list, i, PyTuple_Pack(2, first, second)); // pack creates two strong references
        // so we need to decref both values here to bring their ref count back to 1
        Py_DECREF(first);
        Py_DECREF(second);
    }

    return list;
}

template <bool swap, bool as_dict>
inline PyObject *read_class(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    bool changed_registry = false;
    PyObject *value = PyDict_New(); // value: 1 refcount
    for (int i = 0; i < PyList_Size(node->m_Children); i++)
    {
        TypeTreeNodeObject *child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, i); // no refcount change
        if (child->_data_type == NodeDataType::ManagedReferencesRegistry)
        {
            if (config->has_registry)
            {
                continue;
            }
            else
            {
                changed_registry = true;
                config->has_registry = true;
            }
        }
        PyObject *child_value = read_typetree_value<swap>(reader, child, config); // child_value: 1 refcount
        if (child_value == nullptr)
        {
            Py_DECREF(value); // value: 0 refcount
            return nullptr;
        }
        int set_item_result;
        if constexpr (as_dict == true)
        {
            set_item_result = PyDict_SetItem(value, child->m_Name, child_value); // child_value: 2 refcount
        }
        else
        {
            set_item_result = PyDict_SetItem(value, child->_clean_name, child_value); // child_value: 2 refcount
        }
        if (set_item_result != 0)
        {
            Py_DECREF(value);       // value: 0 refcount
            Py_DECREF(child_value); // child_value: 0 refcount
            return nullptr;
        }
        // PyDict_SetItem increases ref count, so we need to decref here
        Py_DECREF(child_value); // child_value: 1 refcount
    }

    if (changed_registry)
    {
        config->has_registry = false;
    }

    return value;
}

inline PyObject *parse_class(PyObject *kwargs, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    PyObject *instance = nullptr;
    PyObject *clz = nullptr;
    PyObject *args = PyTuple_New(0);
    PyObject *annotations = nullptr;
    PyObject *extras = nullptr;
    // dict iterator values
    PyObject *key, *value = nullptr;
    Py_ssize_t pos;
    // slots check
    PyObject *slots = nullptr;

    if (kwargs == nullptr)
    {
        return nullptr;
    }

    if (node->_data_type == NodeDataType::PPtr)
    {
        clz = PyObject_GetAttrString(config->classes, "PPtr");
        if (clz == nullptr)
        {
            PyErr_SetString(PyExc_ValueError, "Failed to get PPtr class");
            goto PARSE_CLASS_CLEANUP;
        }
        PyDict_SetItemString(kwargs, "assetsfile", config->assetfile);
    }
    else
    {
        clz = PyObject_GetAttr(config->classes, node->m_Type);
        if (clz == nullptr)
        {
            PyErr_Clear();
            clz = PyObject_GetAttrString(config->classes, "UnknownObject");
            if (clz == nullptr)
            {
                PyErr_SetString(PyExc_ValueError, "Failed to get UnknownObject class");
                goto PARSE_CLASS_CLEANUP;
            }
            PyDict_SetItemString(kwargs, "__node__", (PyObject *)node);
        }
    }

    instance = PyObject_Call(clz, args, kwargs);
    if (instance != nullptr)
    {
        goto PARSE_CLASS_CLEANUP;
    }
    PyErr_Clear();

    // if __slots__ is defined, setattr for non-slots attributes will fail
    // so we can skip the extra field check
    slots = PyObject_GetAttrString(clz, "__slots__");
    if (PyTuple_Check(slots) && PyTuple_Size(slots) > 0)
    {
        Py_XDECREF(slots);
        goto PARSE_CLASS_UNKNOWN;
    }
    Py_XDECREF(slots);

    // possibly extra fields
    annotations = get_annotations(clz);
    if (annotations == nullptr)
    {
        PyErr_SetString(PyExc_ValueError, "Failed to get annotations");
        goto PARSE_CLASS_CLEANUP;
    }
    extras = PyDict_New();
    for (int i = 0; i < PyList_Size(node->m_Children); i++)
    {
        TypeTreeNodeObject *child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, i); // - borrowed ref +/- 0
        if (PyDict_Contains(annotations, child->_clean_name) == 1)
        {
            continue;
        }
        PyObject *extra_value = PyDict_GetItem(kwargs, child->_clean_name); // - borrowed ref +/- 0
        if (extra_value == nullptr)
        {
            // The field was skipped while reading (e.g. ManagedReferencesRegistry).
            continue;
        }
        PyDict_SetItem(extras, child->_clean_name, extra_value);            // +1
        PyDict_DelItem(kwargs, child->_clean_name);                         // -1
    }

    if (PyDict_Size(extras) == 0)
    {
        goto PARSE_CLASS_UNKNOWN;
    }

    instance = PyObject_Call(clz, args, kwargs);
    if (instance != nullptr)
    {
        pos = 0;
        while (PyDict_Next(extras, &pos, &key, &value))
        {
            if (PyObject_GenericSetAttr(instance, key, value) != 0)
            {
                Py_DECREF(instance);
                goto PARSE_CLASS_UNKNOWN;
            }
        }
    }
    else
    {
    PARSE_CLASS_UNKNOWN:
        PyErr_Clear();
        // if we still failed to create an instance, fallback to UnknownObject
        Py_DECREF(clz);
        clz = PyObject_GetAttrString(config->classes, "UnknownObject");
        PyDict_SetItemString(kwargs, "__node__", (PyObject *)node);
        // merge extras back into kwargs
        if (extras != nullptr)
        {
            pos = 0;
            while (PyDict_Next(extras, &pos, &key, &value))
            {
                PyDict_SetItem(kwargs, key, value);
            }
        }
        instance = PyObject_Call(clz, args, kwargs);
    }

PARSE_CLASS_CLEANUP:
    Py_DECREF(args);
    Py_DECREF(kwargs);
    Py_XDECREF(clz);
    Py_XDECREF(annotations);
    Py_XDECREF(extras);
    return instance;
}

TypeTreeNodeObject *get_ref_type_node(PyObject *ref_object, PyObject *assetsfile)
{
    if (assetsfile == Py_None)
    {
        PyErr_SetString(PyExc_ValueError, "Reference Type found but no SerializedFile passed as assetsfile to read_typetree!");
        return nullptr;
    }
    PyObject *ref_types = PyObject_GetAttrString(assetsfile, "ref_types");
    if (!ref_types || !PyList_Check(ref_types))
    {
        Py_XDECREF(ref_types);
        PyErr_SetString(PyExc_ValueError, "No SerializedFile.ref_types");
        return nullptr;
    }

    PyObject *type = PyDict_GetItemString(ref_object, "type");
    if (!type)
    {
        Py_DECREF(ref_types);
        PyErr_SetString(PyExc_ValueError, "Failed to get 'type'");
        return nullptr;
    }

    PyObject *cls = nullptr;
    PyObject *ns = nullptr;
    PyObject *asm_ = nullptr;
    if (PyDict_Check(type))
    {
        cls = PyDict_GetItemString(type, "class");
        ns = PyDict_GetItemString(type, "ns");
        asm_ = PyDict_GetItemString(type, "asm");
        Py_XINCREF(cls);
        Py_XINCREF(ns);
        Py_XINCREF(asm_);
    }
    else
    {
        cls = PyObject_GetAttrString(type, "class");
        ns = PyObject_GetAttrString(type, "ns");
        asm_ = PyObject_GetAttrString(type, "asm");
    }

    if (!cls || !ns || !asm_)
    {
        Py_DECREF(ref_types);
        Py_XDECREF(cls);
        Py_XDECREF(ns);
        Py_XDECREF(asm_);
        PyErr_SetString(PyExc_ValueError, "Failed to get 'class', 'ns' or 'asm'");
        return nullptr;
    }

    if (PyUnicode_GetLength(cls) == 0)
    {
        Py_DECREF(ref_types);
        Py_DECREF(cls);
        Py_DECREF(ns);
        Py_DECREF(asm_);
        return (TypeTreeNodeObject *)Py_None;
    }

    Py_ssize_t ref_types_len = PyList_Size(ref_types);
    TypeTreeNodeObject *ref_type_node = nullptr;
    for (Py_ssize_t i = 0; i < ref_types_len; i++)
    {
        PyObject *ref_type = PyList_GetItem(ref_types, i);
        PyObject *m_ClassName = PyObject_GetAttrString(ref_type, "m_ClassName");
        PyObject *m_NameSpace = PyObject_GetAttrString(ref_type, "m_NameSpace");
        PyObject *m_AssemblyName = PyObject_GetAttrString(ref_type, "m_AssemblyName");
        if (!m_ClassName || !m_NameSpace || !m_AssemblyName)
        {
            Py_XDECREF(m_ClassName);
            Py_XDECREF(m_NameSpace);
            Py_XDECREF(m_AssemblyName);
            PyErr_SetString(PyExc_ValueError, "Failed to get 'm_ClassName', 'm_NameSpace' or 'm_AssemblyName'");
            break;
        }

        bool compare_cls = (PyUnicode_Compare(cls, m_ClassName) == 0) && (PyUnicode_Compare(ns, m_NameSpace) == 0) && (PyUnicode_Compare(asm_, m_AssemblyName) == 0);
        Py_DECREF(m_ClassName);
        Py_DECREF(m_NameSpace);
        Py_DECREF(m_AssemblyName);

        if (compare_cls)
        {
            ref_type_node = (TypeTreeNodeObject *)PyObject_GetAttrString(ref_type, "node");
            break;
        }
    }

    Py_DECREF(ref_types);
    Py_XDECREF(cls);
    Py_XDECREF(ns);
    Py_XDECREF(asm_);

    return ref_type_node;
}

template <bool swap>
PyObject *read_typetree_value_array(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config, uint32_t size);

template <bool swap>
PyObject *read_typetree_value(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config);

// Object mode expects the same UnknownObject the generic class path produced
static PyObject *wrap_registry_result(PyObject *value, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    if (config->as_dict)
    {
        return value;
    }
    PyObject *clz = PyObject_GetAttrString(config->classes, "UnknownObject");
    if (clz == nullptr)
    {
        PyErr_SetString(PyExc_ValueError, "Failed to get UnknownObject class");
        Py_DECREF(value);
        return nullptr;
    }
    PyObject *args = PyTuple_Pack(1, (PyObject *)node);
    PyObject *instance = PyObject_Call(clz, args, value);
    Py_DECREF(clz);
    Py_DECREF(args);
    Py_DECREF(value);
    return instance;
}

// #347: version 1 has no count, its objects are read until the Terminus type
template <bool swap>
PyObject *read_managed_references_registry(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    TypeTreeNodeObject *version_node = (TypeTreeNodeObject *)PyList_GET_ITEM(node->m_Children, 0);
    PyObject *version = read_typetree_value<swap>(reader, version_node, config);
    if (version == nullptr)
    {
        return nullptr;
    }
    PyObject *value = PyDict_New();
    PyDict_SetItem(value, config->as_dict ? version_node->m_Name : version_node->_clean_name, version);
    if (PyLong_AsLong(version) != 1)
    {
        Py_DECREF(version);
        for (int i = 1; i < PyList_GET_SIZE(node->m_Children); i++)
        {
            TypeTreeNodeObject *child = (TypeTreeNodeObject *)PyList_GET_ITEM(node->m_Children, i);
            PyObject *child_value = read_typetree_value<swap>(reader, child, config);
            if (child_value == nullptr)
            {
                Py_DECREF(value);
                return nullptr;
            }
            PyDict_SetItem(value, config->as_dict ? child->m_Name : child->_clean_name, child_value);
            Py_DECREF(child_value);
        }
        return wrap_registry_result(value, node, config);
    }
    Py_DECREF(version);

    TypeTreeNodeObject *ref_object_node = (TypeTreeNodeObject *)PyList_GET_ITEM(node->m_Children, 1);
    TypeTreeNodeObject *type_node = (TypeTreeNodeObject *)PyList_GET_ITEM(ref_object_node->m_Children, 0);
    TypeTreeNodeObject *data_node = (TypeTreeNodeObject *)PyList_GET_ITEM(ref_object_node->m_Children, 1);
    PyObject *references = PyList_New(0);
    while (true)
    {
        PyObject *item = PyDict_New();
        PyObject *type_value = read_typetree_value<swap>(reader, type_node, config);
        if (type_value == nullptr)
        {
            Py_DECREF(item);
            Py_DECREF(references);
            Py_DECREF(value);
            return nullptr;
        }
        PyDict_SetItem(item, type_node->m_Name, type_value);
        PyObject *cls, *ns, *asm_;
        if (PyDict_Check(type_value))
        {
            cls = PyDict_GetItemString(type_value, "class");
            ns = PyDict_GetItemString(type_value, "ns");
            asm_ = PyDict_GetItemString(type_value, "asm");
            Py_XINCREF(cls);
            Py_XINCREF(ns);
            Py_XINCREF(asm_);
        }
        else
        {
            cls = PyObject_GetAttrString(type_value, "class");
            ns = PyObject_GetAttrString(type_value, "ns");
            asm_ = PyObject_GetAttrString(type_value, "asm");
        }
        Py_DECREF(type_value);
        bool terminus = cls && ns && asm_ && PyUnicode_CompareWithASCIIString(cls, "Terminus") == 0 &&
                        PyUnicode_CompareWithASCIIString(ns, "UnityEngine.DMAT") == 0 &&
                        PyUnicode_CompareWithASCIIString(asm_, "FAKE_ASM") == 0;
        Py_XDECREF(cls);
        Py_XDECREF(ns);
        Py_XDECREF(asm_);
        if (terminus)
        {
            Py_DECREF(item);
            break;
        }
        TypeTreeNodeObject *ref_node = get_ref_type_node(item, config->assetfile);
        if (ref_node == nullptr)
        {
            Py_DECREF(item);
            Py_DECREF(references);
            Py_DECREF(value);
            return nullptr;
        }
        if (ref_node != (TypeTreeNodeObject *)Py_None)
        {
            PyObject *data_value = read_typetree_value<swap>(reader, ref_node, config);
            Py_DECREF(ref_node);
            if (data_value == nullptr)
            {
                Py_DECREF(item);
                Py_DECREF(references);
                Py_DECREF(value);
                return nullptr;
            }
            PyDict_SetItem(item, data_node->m_Name, data_value);
            Py_DECREF(data_value);
        }
        else
        {
            Py_DECREF(ref_node);
        }
        PyList_Append(references, item);
        Py_DECREF(item);
    }
    PyDict_SetItem(value, config->as_dict ? ref_object_node->m_Name : ref_object_node->_clean_name, references);
    Py_DECREF(references);
    return wrap_registry_result(value, node, config);
}

const NodeDataType SUPPORTED_VALUE_ARRAY_READ_TYPES[] = {
    NodeDataType::u8,
    NodeDataType::u16,
    NodeDataType::u32,
    NodeDataType::u64,
    NodeDataType::s8,
    NodeDataType::s16,
    NodeDataType::s32,
    NodeDataType::s64,
    NodeDataType::f32,
    NodeDataType::f64,
    NodeDataType::boolean,
    NodeDataType::pair,
};

template <bool swap>
PyObject *read_typetree_value(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config)
{
    bool align = node->_align;
    PyObject *value = nullptr;

    switch (node->_data_type)
    {
    case NodeDataType::u8:
        value = read_u8(reader);
        break;
    case NodeDataType::u16:
        value = read_num<uint16_t, swap>(reader);
        break;
    case NodeDataType::u32:
        value = read_num<uint32_t, swap>(reader);
        break;
    case NodeDataType::u64:
        value = read_num<uint64_t, swap>(reader);
        break;
    case NodeDataType::s8:
        value = read_s8(reader);
        break;
    case NodeDataType::s16:
        value = read_num<int16_t, swap>(reader);
        break;
    case NodeDataType::s32:
        value = read_num<int32_t, swap>(reader);
        break;
    case NodeDataType::s64:
        value = read_num<int64_t, swap>(reader);
        break;
    case NodeDataType::f32:
        value = read_num<float, swap>(reader);
        break;
    case NodeDataType::f64:
        value = read_num<double, swap>(reader);
        break;
    case NodeDataType::boolean:
        value = read_bool(reader);
        break;
    case NodeDataType::str:
        value = read_str<swap>(reader);
        break;
    case NodeDataType::bytes:
        value = read_bytes<swap>(reader);
        break;
    case NodeDataType::pair:
        value = read_pair<swap>(reader, node, config);
        break;
    case NodeDataType::ReferencedObject:
    {
        value = PyDict_New();
        PyObject *child_value;
        for (int i = 0; i < PyList_Size(node->m_Children); i++)
        {
            TypeTreeNodeObject *child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, i);
            if (child->_data_type == NodeDataType::ReferencedObjectData)
            {
                TypeTreeNodeObject *ref_node = get_ref_type_node(value, config->assetfile);
                if (!ref_node)
                {
                    PyErr_SetString(PyExc_ValueError, "Failed to get ref type node");
                    Py_DECREF(value);
                    return nullptr;
                }
                else if (ref_node == (TypeTreeNodeObject *)Py_None)
                {
                    Py_DECREF(ref_node);
                    continue;
                }
                child_value = read_typetree_value<swap>(reader, ref_node, config);
                Py_DECREF(ref_node);
            }
            else
            {
                child_value = read_typetree_value<swap>(reader, child, config);
            }

            if (child_value == nullptr)
            {
                Py_DECREF(value);
                return nullptr;
            }
            if (PyDict_SetItem(value, child->m_Name, child_value))
            {
                Py_DECREF(value);
                Py_DECREF(child_value);
                return nullptr;
            }
            // dict increases ref count, so we need to decref here
            Py_DECREF(child_value);
        }
        if (!config->as_dict)
        {
            PyObject *clz = PyObject_GetAttrString(config->classes, "UnknownObject");
            if (clz == nullptr)
            {
                PyErr_SetString(PyExc_ValueError, "Failed to get class");
                Py_DECREF(value);
                return nullptr;
            }
            PyObject *args = PyTuple_Pack(1, (PyObject *)node);
            PyObject *instance = PyObject_Call(clz, args, value);
            Py_DECREF(clz);
            Py_DECREF(args);
            Py_DECREF(value);
            value = instance;
        }
        break;
    }
    case NodeDataType::ManagedReferencesRegistry:
        value = read_managed_references_registry<swap>(reader, node, config);
        break;
    default:
        TypeTreeNodeObject *child = nullptr;
        if (PyList_Size(node->m_Children) > 0)
        {
            child = (TypeTreeNodeObject *)PyList_GetItem(node->m_Children, 0);
        }

        if (child && child->_data_type == NodeDataType::Array)
        {
            // array
            if (PyList_Size(child->m_Children) != 2)
            {
                PyErr_SetString(PyExc_ValueError, "Array node must have 2 children");
                return nullptr;
            }

            if (child->_align)
            {
                align = true;
            }
            int32_t length;
            if (!_read_length<swap>(reader, &length))
            {
                return nullptr;
            }

            child = (TypeTreeNodeObject *)PyList_GetItem(child->m_Children, 1);
            if (std::find(std::begin(SUPPORTED_VALUE_ARRAY_READ_TYPES), std::end(SUPPORTED_VALUE_ARRAY_READ_TYPES), child->_data_type) == std::end(SUPPORTED_VALUE_ARRAY_READ_TYPES))
            {
                value = PyList_New(length);
                if (value == nullptr)
                {
                    return nullptr;
                }
                for (int i = 0; i < length; i++)
                {
                    PyObject *item = read_typetree_value<swap>(reader, child, config);
                    if (item == nullptr)
                    {
                        Py_DECREF(value);
                        return nullptr;
                    }
                    PyList_SetItem(value, i, item);
                }
            }
            else
            {
                value = read_typetree_value_array<swap>(reader, child, config, length);
            }
        }
        else
        {
            // class
            if (config->as_dict)
            {
                value = read_class<swap, true>(reader, node, config);
            }
            else
            {
                value = read_class<swap, false>(reader, node, config);
                value = parse_class(value, node, config);
            }
        }
    }

    if (align && value != nullptr)
    {
        align4(reader);
    }

    return value;
}

template <bool swap>
PyObject *read_typetree_value_array(ReaderT *reader, TypeTreeNodeObject *node, TypeTreeReaderConfigT *config, int32_t count)
{
    bool align = node->_align;
    PyObject *value = nullptr;

    switch (node->_data_type)
    {
    case NodeDataType::u8:
        value = read_u8_array(reader, count);
        break;
    case NodeDataType::u16:
        value = read_num_array<uint16_t, swap>(reader, count);
        break;
    case NodeDataType::u32:
        value = read_num_array<uint32_t, swap>(reader, count);
        break;
    case NodeDataType::u64:
        value = read_num_array<uint64_t, swap>(reader, count);
        break;
    case NodeDataType::s8:
        value = read_s8_array(reader, count);
        break;
    case NodeDataType::s16:
        value = read_num_array<int16_t, swap>(reader, count);
        break;
    case NodeDataType::s32:
        value = read_num_array<int32_t, swap>(reader, count);
        break;
    case NodeDataType::s64:
        value = read_num_array<int64_t, swap>(reader, count);
        break;
    case NodeDataType::f32:
        value = read_num_array<float, swap>(reader, count);
        break;
    case NodeDataType::f64:
        value = read_num_array<double, swap>(reader, count);
        break;
    case NodeDataType::boolean:
        value = read_bool_array(reader, count);
        break;
    case NodeDataType::pair:
        value = read_pair_array<swap>(reader, node, config, count);
        break;
    default:
        std::string error_msg = "Unsupported type for read_value_array: " + std::to_string(node->_data_type);
        PyErr_SetString(PyExc_TypeError, error_msg.c_str());
        value = nullptr;
    }
    if (align && value != nullptr)
    {
        align4(reader);
    }

    return value;
}

static inline void set_none_if_null_n_incref(PyObject **field)
{
    if (*field == nullptr)
    {
        *field = Py_None;
    }
    Py_INCREF(*field);
}

static bool is_null_none_or_type(PyObject *obj, PyTypeObject *type, const char *type_name, const char *field_name)
{
    if (obj == nullptr || obj == Py_None || PyObject_TypeCheck(obj, type))
    {
        return true;
    }
    std::string error_msg = "Expected " + std::string(type_name) + " or None for " + std::string(field_name);
    PyErr_SetString(PyExc_TypeError, error_msg.c_str());
    return false;
}

PyObject *read_typetree(PyObject *self, PyObject *args, PyObject *kwargs)
{
    const char *kwlist[] = {"data", "node", "endian", "as_dict", "assetsfile", "classes", nullptr};
    Py_buffer view;
    PyObject *node = nullptr;
    int as_dict = 1;
    PyObject *value = nullptr;
    Py_ssize_t bytes_read = 0;
    ReaderT reader;

    volatile uint16_t bint = 0x0100;
    volatile bool is_big_endian = ((uint8_t *)&bint)[0] == 1;

    TypeTreeReaderConfigT config = {
        false,
        nullptr,
        nullptr,
        false,
    };

    char endian;
    bool swap;

    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "y*OC|pOO", (char **)kwlist, &view, &node, &endian, &as_dict, &config.assetfile, &config.classes))
    {
        goto READ_TYPETREE_CLEANUP;
    }

    set_none_if_null_n_incref(&config.assetfile);
    set_none_if_null_n_incref(&config.classes);

    config.as_dict = as_dict == 1;
    if (!config.as_dict)
    {
        if (config.classes == Py_None)
        {
            PyErr_SetString(PyExc_ValueError, "classes must be set if not as dict");
            goto READ_TYPETREE_CLEANUP;
        }
    }

    switch (endian)
    {
    case '<':
        if (is_big_endian)
        {
            swap = true;
        }
        else
        {
            swap = false;
        }
        break;
    case '>':
        if (is_big_endian)
        {
            swap = false;
        }
        else
        {
            swap = true;
        }
        break;
    default:
    {
        Py_DECREF(config.assetfile);
        Py_DECREF(config.classes);
        PyErr_SetString(PyExc_ValueError, "Invalid endian");
        return nullptr;
    }
    }

    reader = {static_cast<uint8_t *>(view.buf), static_cast<uint8_t *>(view.buf) + view.len, static_cast<uint8_t *>(view.buf)};

    if (swap)
    {
        value = read_typetree_value<true>(&reader, (TypeTreeNodeObject *)node, &config);
    }
    else
    {
        value = read_typetree_value<false>(&reader, (TypeTreeNodeObject *)node, &config);
    }

    bytes_read = reader.ptr - reader.start;

READ_TYPETREE_CLEANUP:
    if (view.buf)
    {
        PyBuffer_Release(&view);
    }
    Py_XDECREF(config.assetfile);
    Py_XDECREF(config.classes);

    return (value != nullptr) ? Py_BuildValue("(Nn)", value, bytes_read) : nullptr;
}

// TypeTreeNode impl
static void TypeTreeNode_finalize(TypeTreeNodeObject *self)
{
    Py_CLEAR(self->m_Level);
    Py_CLEAR(self->m_Type);
    Py_CLEAR(self->m_Name);
    Py_CLEAR(self->m_ByteSize);
    Py_CLEAR(self->m_TypeFlags);
    Py_CLEAR(self->m_Version);
    Py_CLEAR(self->m_VariableCount);
    Py_CLEAR(self->m_Index);
    Py_CLEAR(self->m_MetaFlag);
    Py_CLEAR(self->m_RefTypeHash);
    Py_CLEAR(self->m_Children);
    Py_CLEAR(self->_clean_name);
}

static const std::map<const char *, NodeDataType> typeToNodeDataType = {
    {"SInt8", NodeDataType::s8},
    {"UInt8", NodeDataType::u8},
    {"char", NodeDataType::u8},
    {"short", NodeDataType::s16},
    {"SInt16", NodeDataType::s16},
    {"unsigned short", NodeDataType::u16},
    {"UInt16", NodeDataType::u16},
    {"int", NodeDataType::s32},
    {"SInt32", NodeDataType::s32},
    {"unsigned int", NodeDataType::u32},
    {"UInt32", NodeDataType::u32},
    {"Type*", NodeDataType::u32},
    {"long long", NodeDataType::s64},
    {"SInt64", NodeDataType::s64},
    {"unsigned long long", NodeDataType::u64},
    {"UInt64", NodeDataType::u64},
    {"FileSize", NodeDataType::u64},
    {"float", NodeDataType::f32},
    {"double", NodeDataType::f64},
    {"bool", NodeDataType::boolean},
    {"string", NodeDataType::str},
    {"TypelessData", NodeDataType::bytes},
    {"pair", NodeDataType::pair},
    {"Array", NodeDataType::Array},
    {"ReferencedObject", NodeDataType::ReferencedObject},
    {"ReferencedObjectData", NodeDataType::ReferencedObjectData},
    {"ManagedReferencesRegistry", NodeDataType::ManagedReferencesRegistry},
};

static inline bool get_node_data_type(PyObject *py_type, NodeDataType &out)
{
    if (py_type == Py_None)
    {
        out = NodeDataType::unk;
        return false;
    }
    Py_ssize_t type_size = 0;
    const char* type = PyUnicode_AsUTF8AndSize(py_type, &type_size);
    if (type == nullptr) {
        return true;
    }

    if (type[0] == 'P' && type[1] == 'P' && type[2] == 't' && type[3] == 'r' && type[4] == '<')
    {
        out = NodeDataType::PPtr;
        return false;
    }
    else
    {
        for (auto it = typeToNodeDataType.begin(); it != typeToNodeDataType.end(); ++it)
        {
            if (strcmp(it->first, type) == 0)
            {
                out = it->second;
                return false;
            }
        }
    }
    out = NodeDataType::unk;
    return false;
}

static int TypeTreeNode_init(TypeTreeNodeObject *self, PyObject *args, PyObject *kwargs)
{
    const char *kwlist[] = {
        "m_Level",
        "m_Type",
        "m_Name",
        "m_ByteSize",
        "m_Version",
        "m_Children",
        "m_TypeFlags",
        "m_VariableCount",
        "m_Index",
        "m_MetaFlag",
        "m_RefTypeHash",
        "_clean_name",
        nullptr};

    // ensure all fields are set to 0
    // in case init fails, so that dealloc doesn't segfault
    self->m_Level = nullptr;
    self->m_Type = nullptr;
    self->m_Name = nullptr;
    self->m_ByteSize = nullptr;
    self->m_TypeFlags = nullptr;
    self->m_Version = nullptr;
    self->m_Children = nullptr;
    self->m_VariableCount = nullptr;
    self->m_Index = nullptr;
    self->m_MetaFlag = nullptr;
    self->m_RefTypeHash = nullptr;
    self->_clean_name = nullptr;

    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "O!O!O!O!O!|OOOOOOO", (char **)kwlist,
                                     // required fields
                                     &PyLong_Type, &self->m_Level,
                                     &PyUnicode_Type, &self->m_Type,
                                     &PyUnicode_Type, &self->m_Name,
                                     &PyLong_Type, &self->m_ByteSize,
                                     &PyLong_Type, &self->m_Version,
                                     // optional fields
                                     &self->m_Children,
                                     &self->m_TypeFlags,
                                     &self->m_VariableCount,
                                     &self->m_Index,
                                     &self->m_MetaFlag,
                                     &self->m_RefTypeHash,
                                     &self->_clean_name))
    {
        return -1;
    }

    // incref to keep values alive
    Py_INCREF(self->m_Level);
    Py_INCREF(self->m_Type);
    Py_INCREF(self->m_Name);
    Py_INCREF(self->m_ByteSize);
    Py_INCREF(self->m_Version);

    // optional values - can still be nullptr
    if (self->m_Children == nullptr || self->m_Children == Py_None)
    {
        if (self->m_Children == Py_None)
        {
            // in older Python's Py_None is not immortal
            Py_DECREF(self->m_Children);
        }
        self->m_Children = PyList_New(0);
    }
    else
    {
        Py_INCREF(self->m_Children);
    }

    if (!is_null_none_or_type(self->m_TypeFlags, &PyLong_Type, "int", "m_TypeFlags") ||
        !is_null_none_or_type(self->m_VariableCount, &PyLong_Type, "int", "m_VariableCount") ||
        !is_null_none_or_type(self->m_Index, &PyLong_Type, "int", "m_Index") ||
        !is_null_none_or_type(self->m_MetaFlag, &PyLong_Type, "int", "m_MetaFlag") ||
        !is_null_none_or_type(self->m_RefTypeHash, &PyLong_Type, "int", "m_RefTypeHash"))
        return -1;

    set_none_if_null_n_incref(&self->m_TypeFlags);
    set_none_if_null_n_incref(&self->m_VariableCount);
    set_none_if_null_n_incref(&self->m_Index);
    set_none_if_null_n_incref(&self->m_MetaFlag);
    set_none_if_null_n_incref(&self->m_RefTypeHash);

    // set private fields required for fast access
    if (get_node_data_type(self->m_Type, self->_data_type)){
        return -1;
    }
    self->_align = (self->m_MetaFlag != Py_None && PyLong_AsLong(self->m_MetaFlag) & 0x4000);

    if (self->_clean_name == nullptr){
        Py_ssize_t sname_size = 0;
        const char* sname_c = PyUnicode_AsUTF8AndSize(self->m_Name, &sname_size);
        if (sname_c == nullptr) {
            return -1;
        }
        const std::string sname(sname_c, static_cast<std::size_t>(sname_size));
        std::string sclean_name = clean_name(sname);
        self->_clean_name = PyUnicode_FromString(sclean_name.c_str()); // comes with strong ref
    } else {
        Py_INCREF(self->_clean_name);
    }
    return 0;
}

static PyObject *TypeTreeNode_repr(TypeTreeNodeObject *self)
{
    return PyUnicode_FromFormat(
        "TypeTreeNode(m_Level=%R, m_Type=%R, m_Name=%R, m_MetaFlag=%R)",
        self->m_Level,
        self->m_Type,
        self->m_Name,
        self->m_MetaFlag);
}

static PyMemberDef TypeTreeNode_members[] = {
    {"m_Level", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Level), 0, ""},
    {"m_Type", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Type), 0, ""},
    {"m_Name", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Name), 0, ""},
    {"m_ByteSize", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_ByteSize), 0, ""},
    {"m_TypeFlags", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_TypeFlags), 0, ""},
    {"m_Version", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Version), 0, ""},
    {"m_Children", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Children), 0, ""},
    {"m_VariableCount", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_VariableCount), 0, ""},
    {"m_Index", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_Index), 0, ""},
    {"m_MetaFlag", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_MetaFlag), 0, ""},
    {"m_RefTypeHash", T_OBJECT_EX, offsetof(TypeTreeNodeObject, m_RefTypeHash), 0, ""},
    {"_clean_name", T_OBJECT_EX, offsetof(TypeTreeNodeObject, _clean_name), 0, ""},
    {nullptr} /* Sentinel */
};

static PyType_Slot TypeTreeNode_slots[] = {
    {Py_tp_doc, (void*)"TypeTreeNode objects"},
    {Py_tp_new, (void*)PyType_GenericNew},
    {Py_tp_init, (void*)TypeTreeNode_init},
    {Py_tp_members, (void*)TypeTreeNode_members},
    {Py_tp_finalize, (void*)TypeTreeNode_finalize},
    {Py_tp_repr, (void*)TypeTreeNode_repr},
    {0, nullptr}
};

static PyType_Spec TypeTreeNode_spec = {
    "TypeTreeHelper.TypeTreeNode",
    sizeof(TypeTreeNodeObject),
    0,
    Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    TypeTreeNode_slots
};

static PyObject* TypeTreeNodeType = nullptr;

int add_typetreenode_to_module(PyObject *m)
{
    TypeTreeNodeType = PyType_FromSpec(&TypeTreeNode_spec);
    if (TypeTreeNodeType == nullptr) {
        Py_DECREF(m);
        return -1;
    }

    Py_INCREF(TypeTreeNodeType);
    if (PyModule_AddObject(m, "TypeTreeNode", TypeTreeNodeType) < 0) {
        Py_DECREF(TypeTreeNodeType);
        Py_DECREF(TypeTreeNodeType);
        Py_DECREF(m);
        return -1;
    }

    if (prepare_get_annotations(m) != 0){
        return -1;
    }
    return 0;
}
