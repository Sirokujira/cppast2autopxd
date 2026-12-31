// What the typedefs a header USES stand for (FEASIBILITY.md #80).
//
// cppast does not look into included headers, so `uLong crc(uLong)` tells it
// nothing about uLong. libclang knows, and is linked anyway: the header is
// parsed once more, and every reference it makes to a typedef is followed.
// Following references, not collecting typedefs by name, is the point: two
// headers can each have an `index_t`, and only one is the one meant here.
#pragma once

#include <clang-c/Index.h>

#include <map>
#include <string>
#include <vector>

class ForeignTypes
{
public:
    // Name -> Cython type, under the bare and the qualified name. "" for a
    // name with two meanings in this header, or one Cython cannot spell.
    // What needs a cimport is written `std::vector[int]`.
    static std::map<std::string, std::string> read(const std::string& path,
                                                   const std::vector<std::string>& flags)
    {
        std::vector<const char*> args = {"-I."};             // as cppast does
        for(const auto& f : flags) args.push_back(f.c_str());
        ForeignTypes self;
        CXIndex index = clang_createIndex(0, 0);
        CXTranslationUnit tu = nullptr;
        const auto error = clang_parseTranslationUnit2(
            index, path.c_str(), args.data(), (int)args.size(), nullptr, 0,
            CXTranslationUnit_Incomplete | CXTranslationUnit_KeepGoing |
                CXTranslationUnit_SkipFunctionBodies, &tu);
        if(error == CXError_Success && tu)
        {
            self.main_ = clang_getFile(tu, path.c_str());
            clang_visitChildren(clang_getTranslationUnitCursor(tu), visit, &self);
            clang_disposeTranslationUnit(tu);
        }
        clang_disposeIndex(index);
        return self.types_;
    }

private:
    CXFile main_ = nullptr;
    std::map<std::string, std::string> types_;

    static std::string text(CXString s)
    {
        const char* c = clang_getCString(s);
        std::string r = c ? c : "";
        clang_disposeString(s);
        return r;
    }

    // Where a macro is expanded counts, not where it is written.
    bool inMainFile(CXCursor c) const
    {
        CXFile file = nullptr;
        clang_getExpansionLocation(clang_getCursorLocation(c), &file, nullptr, nullptr, nullptr);
        return file && main_ && clang_File_isEqual(file, main_);
    }

    static bool isTypedef(CXCursor c)
    {
        const auto k = clang_getCursorKind(c);
        return k == CXCursor_TypedefDecl || k == CXCursor_TypeAliasDecl;
    }

    static std::string qualified(CXCursor c)
    {
        std::string name = text(clang_getCursorSpelling(c));
        for(CXCursor p = clang_getCursorSemanticParent(c);
            !clang_Cursor_isNull(p) && !clang_isInvalid(clang_getCursorKind(p)) &&
            clang_getCursorKind(p) != CXCursor_TranslationUnit;
            p = clang_getCursorSemanticParent(p))
        {
            if(clang_getCursorKind(p) == CXCursor_Namespace && clang_Cursor_isInlineNamespace(p))
                continue;                                    // std::__1, std::__cxx11
            const std::string outer = text(clang_getCursorSpelling(p));
            if(!outer.empty()) name = outer + "::" + name;
        }
        return name;
    }

    static CXChildVisitResult visit(CXCursor c, CXCursor, CXClientData data)
    {
        auto& self = *static_cast<ForeignTypes*>(data);
        if(!self.inMainFile(c)) return CXChildVisit_Continue;
        if(clang_getCursorKind(c) == CXCursor_TypeRef)
        {
            const CXCursor decl = clang_getCursorReferenced(c);
            if(isTypedef(decl))
            {
                const std::string type = self.render(clang_getCursorType(decl), 0);
                self.add(text(clang_getCursorSpelling(decl)), type);
                self.add(qualified(decl), type);
            }
        }
        return CXChildVisit_Recurse;
    }

    void add(const std::string& name, const std::string& type)
    {
        const auto known = types_.emplace(name, type);
        if(!known.second && known.first->second != type) known.first->second.clear();
    }

    // "" for what Cython cannot spell.
    std::string render(CXType t, int depth) const
    {
        if(depth > 32) return "";
        const std::string constness = clang_isConstQualifiedType(t) ? "const " : "";
        CXCursor decl = clang_getTypeDeclaration(t);
        if(t.kind != CXType_Pointer && isTypedef(decl))
        {
            // Not int64_t's `long`, which is `long long` elsewhere.
            const std::string name = text(clang_getCursorSpelling(decl));
            for(const char* s : {"size_t", "ssize_t", "ptrdiff_t"})
                if(name == s) return constness + name;
            for(const char* s : {"int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t",
                                 "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "intmax_t",
                                 "uintmax_t"})
                if(name == s) return constness + "std::" + name;
            const std::string under = render(clang_getTypedefDeclUnderlyingType(decl), depth + 1);
            if(under.empty() || constness.empty() || under.rfind("const ", 0) == 0) return under;
            return under.back() == '*' ? "" : constness + under;   // `char* const`
        }
        if(t.kind != CXType_Pointer) t = clang_getCanonicalType(t);
        switch(t.kind)
        {
        case CXType_Void: return constness + "void";
        case CXType_Bool: return constness + "std::bool";
        case CXType_Char_S: case CXType_Char_U: return constness + "char";
        case CXType_SChar: return constness + "signed char";
        case CXType_UChar: return constness + "unsigned char";
        case CXType_WChar: return constness + "std::wchar_t";
        case CXType_Short: return constness + "short";
        case CXType_UShort: return constness + "unsigned short";
        case CXType_Int: return constness + "int";
        case CXType_UInt: return constness + "unsigned int";
        case CXType_Long: return constness + "long";
        case CXType_ULong: return constness + "unsigned long";
        case CXType_LongLong: return constness + "long long";
        case CXType_ULongLong: return constness + "unsigned long long";
        case CXType_Float: return constness + "float";
        case CXType_Double: return constness + "double";
        case CXType_LongDouble: return constness + "long double";
        case CXType_Pointer:
        {
            const std::string to = render(clang_getPointeeType(t), depth + 1);
            return to.empty() ? "" : to + "*";               // a const pointer copies fine
        }
        case CXType_Record: case CXType_Enum: break;
        default: return "";
        }

        // Another header may have declared the class first.
        if(!clang_Cursor_isNull(clang_getCursorDefinition(decl)))
            decl = clang_getCursorDefinition(decl);
        const std::string name = qualified(decl);
        if(name == "std::basic_string")
            return clang_getCanonicalType(clang_Type_getTemplateArgumentAsType(t, 0)).kind ==
                           CXType_Char_S ? constness + "std::string" : "";
        struct Template { const char* name; int args; };
        static const Template templates[] = {
            {"vector", 1}, {"deque", 1}, {"list", 1}, {"set", 1}, {"multiset", 1}, {"map", 2},
            {"multimap", 2}, {"unordered_map", 2}, {"unordered_set", 1}, {"pair", 2},
            {"optional", 1}, {"shared_ptr", 1}, {"unique_ptr", 1}, {"weak_ptr", 1}};
        for(const auto& tpl : templates)
        {
            if(name != std::string("std::") + tpl.name) continue;
            std::string args;
            for(int i = 0; i < clang_Type_getNumTemplateArguments(t); ++i)
            {
                const CXType a = clang_Type_getTemplateArgumentAsType(t, (unsigned)i);
                if(i >= tpl.args)
                {
                    // An allocator of its own makes it another type.
                    if(text(clang_getTypeSpelling(a)).rfind("std::", 0) != 0) return "";
                    continue;
                }
                const std::string arg = render(a, depth + 1);
                if(arg.empty()) return "";
                args += (i ? ", " : "") + arg;
            }
            return args.empty() ? "" : constness + name + "[" + args + "]";
        }
        // A class of this very header; whether the pxd has it is for the
        // caller to see.
        if(clang_Type_getNumTemplateArguments(t) > 0 || !inMainFile(decl) ||
           clang_Cursor_isAnonymous(decl))
            return "";
        const auto parent = clang_getCursorKind(clang_getCursorSemanticParent(decl));
        for(auto k : {CXCursor_ClassDecl, CXCursor_StructDecl, CXCursor_UnionDecl,
                      CXCursor_ClassTemplate, CXCursor_ClassTemplatePartialSpecialization})
            if(parent == k) return "";                       // needs its outer class
        return constness + text(clang_getCursorSpelling(decl));
    }
};
