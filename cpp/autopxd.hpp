#pragma once
#include <iostream>
#include <fstream>
#include <stack>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include <cctype>

#include <cppast/libclang_parser.hpp>        // for libclang_parser, libclang_compile_config, cpp_entity,...
#include <cppast/visitor.hpp>                // for visit()
#include <cppast/code_generator.hpp>         // for generate_code()
// override parameter
//#include <type_safe/flag_set.hpp>            // ref
//#include <type_safe/index.hpp>
#include <cppast/cpp_entity.hpp>
#include <cppast/cpp_entity_ref.hpp>

#include <cppast/cpp_entity_kind.hpp>        // for the cpp_entity_kind definition
#include <cppast/cpp_forward_declarable.hpp> // for is_definition()
#include <cppast/cpp_namespace.hpp>          // for cpp_namespace
#include <cppast/cpp_class.hpp>             // for cpp_class::bases() (#64)
#include <cppast/cpp_class_template.hpp>    // for cpp_class_template::class_()
#include <cppast/cpp_enum.hpp>              // for cpp_enum::is_scoped() (#62)
#include <cppast/cpp_array_type.hpp>
#include <cppast/cpp_expression.hpp>
#include <cppast/cpp_function.hpp>
#include <cppast/cpp_member_function.hpp>
#include <cppast/cpp_member_variable.hpp>
#include <cppast/cpp_type_alias.hpp>
#include <cppast/cpp_function_template.hpp>  // for cpp_function_template (free fn templates)
#include <cppast/cpp_template_parameter.hpp> // for template parameter names

// Class 
#include "nodes.h"
#include "code_gen.hpp"

// Doxygen XML doc-comment interface. doxmlintf.h declares only abstract
// (pure-virtual) interfaces, so including it is header-only and costs nothing
// at link time. The actual (Qt-based) doxmlparser *library* is only required
// when USE_DOXYGEN is defined, which gates the single factory call
// (createObjectModel) and the runtime doc lookups below.
// doxmlintf.h uses the non-standard integer type `uint`, which is not provided
// by default on macOS; <sys/types.h> defines it (and is harmless elsewhere).
#include <sys/types.h>
#include "doxmlintf.h"

using namespace std;

/*! @brief  Pxd ファイル生成の大本クラス
    @remark cppast 側で対処可能な項目との切り分けを見ておくこと
            code_generator の定義はこちらに書くべき?
*/
class AutoPxd
{
private:
    // hファイル(root ファイル)
    // namespace(階層になるケースがあるため複数?)
    // class定義(階層になるケースがあるため複数?)
    // template付 class定義
    // template 定義
    // struct 定義
    // → 上記パラメータを同一で扱えるように基底クラスを用意する?

    // pxd ファイル書き出し用
    std::string autopxd_file;
    std::ofstream fout_pxd;
    std::string base_filename;
    // Just the header's basename (e.g. "simple.h"); used in the
    // `cdef extern from "<header>"` line. Cython resolves it via the include
    // search path, so an absolute path is both unnecessary and non-portable.
    std::string header_name;

    // 記述ルール取り込み?
    // std::vector<std::stack<PxdNode*>> declStack;
    std::vector<std::vector<PxdNode*>> declStack;

    // doxygen parser. The member is always declared (so the doc-lookup helper
    // methods that reference it still compile), but it is only constructed via
    // the doxmlparser factory when USE_DOXYGEN is enabled; otherwise it stays
    // null and those helpers are unreferenced (dropped by -dead_strip).
#ifdef USE_DOXYGEN
    IDoxygen* doxygen = createObjectModel();
#else
    IDoxygen* doxygen = nullptr;
#endif

    // std::vector<std::string> pxd_lines;
    // std::string namespace_str;
    // std::string class_str;
    std::stack<std::string> namespaceStack;
    std::stack<std::string> classNameStack;

    // Names of the namespaces currently open, in declaration order
    // (outermost first). Unlike namespaceStack (which is destructively consumed
    // when the `cdef extern from ... namespace` header is emitted), this is kept
    // for the lifetime of the block so emitted declarations can strip the
    // `Namespace::` qualifier — inside a Cython namespace block types must be
    // referred to unqualified (e.g. `Point`, not `demo::Point`).
    std::vector<std::string> currentNamespaceNames;

    // --extra_cimport lines (verbatim `from X cimport Y`), seeded into the
    // hoisted import list; --typemap FROM=TO word-boundary substitutions,
    // applied to the final body before the symbol-driven import passes so a
    // substitution target like uint32_t picks up its own import. Both mirror
    // the Python implementation's extra_cimports / typemap.substitutions.
    std::vector<std::string> extraCimports;
    std::set<std::string> typedefNamed;         // `typedef struct {...} X;` (#81)
    std::set<std::string> namesEndingInConst;   // see normalizeDeclSpacing
    std::vector<std::string> typemapSubstitutions;

    // --extern_from: the path written into `cdef extern from "..."`. The pxd is
    // generated from a self-contained MIRROR header, but the C++ compiler must
    // include the REAL one (`pcl/point_cloud.h`), so the two names differ. Empty
    // means "use the parsed file's basename", the previous behaviour.
    std::string externFromOverride;

    // --no_nogil / --except_plus: the counterparts of the Python
    // implementation's `nogil` and `except_plus` emitter options.
    bool emitNogil = true;
    bool emitExceptPlus = false;

    // --namespace: keep only the `cdef extern from ... namespace "X"` blocks
    // whose X is listed (exact match, like the Python filter: "pcl" does not
    // cover "pcl::io"; "" is the file-level block). Empty = keep everything.
    std::vector<std::string> allowedNamespaces;

    // Template type-parameter names of the function template currently being
    // entered. cppast represents a free function template as a
    // function_template_t proxy wrapping the real function_t; the proxy carries
    // the parameters. We capture them here so the inner function_t can emit the
    // Cython form `RetType name[T, ...](params)`.
    std::vector<std::string> pendingFunctionTemplateParams;

    // Names of the classes whose body we are currently emitting. Used to strip
    // the redundant `ClassName::` scope from members (e.g. a method returning
    // `Status::Code` inside `cdef cppclass Status` must say just `Code`).
    std::vector<std::string> currentClassNames;

    // class に定義している template の型情報のリスト
    std::vector<std::string> classTemplateNames;

    std::string class_access_str;
    std::string const_str;
    bool isClass;
    bool isClassAccessPublic;
    // #62: (isClass, isClassAccessPublic) of the ENCLOSING class, saved when
    // a nested class/struct is entered and restored on its exit. Both were
    // single flags before, so `struct In {...};` inside `class K` turned K
    // into "a struct" for the rest of its body and its private members
    // leaked into the pxd.
    std::vector<std::pair<bool, bool>> classCtxStack;
    // #64: public bases by qualified class name (`ns::Outer::Inner`), as C++
    // spells them. Written into the class headers by the last pass.
    std::map<std::string, std::vector<std::string>> classBases;
    // Types declared in a private or protected section, by the C++ path of
    // the class: public declarations may name them, a pxd cannot.
    mutable std::map<std::string, std::vector<std::string>> hiddenTypes;
    bool isEnumClassInFlag;
    bool isAnonymous;
    int indentCount;
    bool isFileEnd;

    // class 内の Template について格納
    // (Template 付関数呼び出し時の引数をチェックするために使用する。)
    // class に複数の Template が設定されている可能性があるため、以下の形にしている。
    std::vector<std::string> classTemplates;
    
    // ヘッダ解析時の処理として
    std::string workingFolder;

public:
    // See foreign_types.hpp (#80).
    std::function<std::map<std::string, std::string>()> foreignTypesSource;

    // AutoPxd(const std::string& filename, const std::string& output_folder = ".")
    AutoPxd(const std::string& filename, const std::string& output_folder = ".", const std::string& xml_folder = "",
            const std::vector<std::string>& extra_cimports = {},
            const std::vector<std::string>& typemap_substitutions = {},
            const std::string& extern_from = "", bool emit_nogil = true, bool emit_except_plus = false,
            const std::vector<std::string>& allowed_namespaces = {})
        : extraCimports(extra_cimports), typemapSubstitutions(typemap_substitutions),
          externFromOverride(extern_from), emitNogil(emit_nogil), emitExceptPlus(emit_except_plus),
          allowedNamespaces(allowed_namespaces)
    {
        // そのまま設定すると、絶対パスになるため
        // 相対パスとして設定すること。
        base_filename = filename;

        // 拡張子取り除き
        // win
        // int path_i = base_filename.find_last_of("\\") + 1;
        int path_i = base_filename.find_last_of("/") + 1;
        int ext_i = base_filename.find_last_of(".");
        std::string filename_without_ext = base_filename.substr(path_i, ext_i - path_i);
        std::string extname = base_filename.substr(ext_i, base_filename.size() - ext_i);
        // header basename for the `cdef extern from` line, unless --extern_from
        // named the real header the C++ compiler has to include instead.
        header_name = externFromOverride.empty() ? base_filename.substr(path_i)
                                                 : externFromOverride;

        // autopxd_file = base_filename + ".pxd";
        // autopxd_file = filename_without_ext + ".pxd";
        autopxd_file = output_folder + "/" + filename_without_ext + ".pxd";
        // class_str = "";
        std::cout << autopxd_file << "\n";

#ifdef USE_DOXYGEN
        if(!xml_folder.empty())
        {
            // xml ファイルの解析処理を実行する
            if (doxygen->readXMLDir(xml_folder.c_str()))
            {
                // Debug
                printDoxygen(doxygen);

                // 同一ファイル名(絶対パスも?)である場合、ドキュメントの対象関数、変数を即検索できるように index を用意する?
                // キー名として関数名を設定する?(override しているケースはどうする?)
            }
            else
            {
                cout << "Could not read files." << endl << flush;
            }
        }
#else
        (void)xml_folder;
#endif

        class_access_str = "";
        isClass = false;
        isClassAccessPublic = false;
        isEnumClassInFlag = false;
        indentCount = 0;
        isFileEnd = false;

        // open target write pxd file
        fout_pxd.open(autopxd_file, std::ios::out);
    }

    // 
    virtual ~AutoPxd()
    {
#ifdef USE_DOXYGEN
        if (doxygen != nullptr)
        {
            doxygen->release();
            doxygen = nullptr;
        }
#endif

        // close target write pxd file
        fout_pxd.close();
    }

    // prints the AST of a file
    void autopxd_ast(const cppast::cpp_file& file)
    {
        // print file name
        // fout_pxd << "AST for '" << file.name() << "':\n";
        std::vector<std::string> refLines = {};
        std::vector<PxdNode*> refNodes = {};
        PxdNode* tmpPxdNode = nullptr;
        bool node_continue = true;
        bool container_start = true;
        bool isIndentCountUp = false;

        // Whether the block currently open in refLines is the FILE-LEVEL one
        // (`cdef extern from "file":`, written once at file start). A
        // namespace header closes it; a file-level entity after that has to
        // re-open it (#60).
        bool fileLevelBlockOpen = true;

        // Emit the `cdef extern from "file" namespace "ns::...":` header once,
        // before the first top-level entity inside a namespace. This must run
        // whether that entity is the last child or not (a namespace containing a
        // single class takes the last_child path), so it is shared by both
        // container_entity_enter branches below.
        auto emitNamespaceHeader = [&]() {
            if(!container_start) return;
            // Build from currentNamespaceNames (outermost first, kept in sync
            // by the namespace enter/exit events below). The old code drained
            // namespaceStack, which reversed nested namespaces into
            // "traits::pcl" AND emptied the stack, so siblings after a nested
            // namespace lost their qualification entirely.
            // An ANONYMOUS namespace has no name to spell: its members are used
            // as if they belonged to the enclosing one (#65).
            std::string blockNamespace;
            for(const auto& n : currentNamespaceNames)
            {
                if(n.empty()) continue;
                if(!blockNamespace.empty()) blockNamespace += "::";
                blockNamespace += n;
            }
            if(!blockNamespace.empty())
            {
                std::string headerRef = "\n";
                headerRef += "cdef extern from \"" + header_name + "\" namespace \"";
                headerRef += blockNamespace;
                headerRef += "\":\n";
                refLines.push_back(headerRef);
                fileLevelBlockOpen = false;
                container_start = false;
            }
            else if(!fileLevelBlockOpen)
            {
                // #60: a file-level entity AFTER a namespace block. Before
                // this branch it was appended to whatever block was open
                // last -- the namespace's -- so `int after();` following
                // `namespace a { ... }` was declared under `namespace "a"`
                // and Cython linked it as `a::after` (limitation 2e). The
                // Python emitter re-opens the file-level block here; do the
                // same. (At file start the block is already open, so nothing
                // is emitted twice. An include/using/macro entity reaches
                // this point too and writes nothing, so the re-opened block
                // CAN come out empty; the drop-empty-blocks pass removes it,
                // and #61 keeps such a header from counting as a
                // --namespace match.)
                refLines.push_back("\ncdef extern from \"" + header_name + "\":\n");
                fileLevelBlockOpen = true;
                container_start = false;
            }
        };

        // The container whose children the hook below refused; its exit event
        // still arrives and must not touch the indent level.
        const cppast::cpp_entity* skippedContainer = nullptr;

        // recursively visit file and all children
        cppast::visit(file, [&](const cppast::cpp_entity& e, cppast::visitor_info info) {
            if(skippedContainer != nullptr)
            {
                if(skippedContainer == &e) skippedContainer = nullptr;
                return true;
            }
            if(info.is_new_entity())
            {
                std::string note;
                if(isLeftOut(e, info, note))
                {
                    if(!note.empty())
                    {
                        emitNamespaceHeader();
                        refLines.push_back(std::string(4 * indentCount, ' ') + note + "\n");
                    }
                    if(info.event != cppast::visitor_info::container_entity_enter) return true;
                    skippedContainer = &e;
                    return false;
                }
            }

            std::cout << "\n";
            std::cout << "is_new_entity : ";
            std::cout << info.is_new_entity();
            std::cout << "\n";

            // if(indentCount

            if (e.kind() == cppast::cpp_entity_kind::file_t)
            {
                // ファイル先頭/終端で通知される?
                std::cout << "file_t";
                std::cout << "\n";

                if(isFileEnd)
                {
                    // ファイル終端処理
                    // enum 定義
                    // NodeType の判断を行う。
                    // container_entity_enter のタイミングで実行?
                    PxdNode* enumNode = new EnumPxdNode("", refLines);
                    refNodes.push_back(enumNode);
                    refLines = {};
                    node_continue = true;
                }
                else
                {
                    // ファイル先頭処理
                    // Note: クラス/Enum の先頭解析時に追加する。-> 存在しないケースの対応 -> 他のケース対処でNG
                    // ここに置くこともNG : namespace_t の対応があるため。
                    std::string headerRef = "\n";
                    headerRef += "cdef extern from \"" + header_name + "\":" + "\n";
                    refLines.push_back(headerRef);
                    indentCount++;
                    isFileEnd = true;
                }

                // no need to do anything for a file,
                // templated and friended entities are just proxies, so skip those as well
                // return true to continue visit for children
                return true;
            }
            else if (e.kind() == cppast::cpp_entity_kind::class_t && cppast::is_templated(e))
            {
                // A templated class/struct appears twice in the AST: the
                // class_template_t proxy (which carries the template
                // parameters) and this inner class_t definition
                // (is_templated()==true) that holds the members. Emit the class
                // line only via the proxy; skip this duplicate entirely — no
                // line and no indent change — but keep visiting its children so
                // the members are emitted one level under the proxy.
                std::cout << "skip templated inner class_t\n";
                return true;
            }
            else if (e.kind() == cppast::cpp_entity_kind::function_template_t)
            {
                // A free function template is a transparent proxy whose child
                // is the real function_t (is_templated()==true), which the
                // normal path emits. Unlike a class template, there is no outer
                // line to emit here, so do NOT add/remove an indent level for
                // the proxy (it would push the inner function one level too
                // deep). Capture the template parameter names so the inner
                // function_t can emit the Cython form `Ret name[T, ...](...)`.
                std::cout << "transparent function_template_t proxy\n";
                if(info.event == cppast::visitor_info::container_entity_enter)
                {
                    pendingFunctionTemplateParams.clear();
                    auto& tmpl = static_cast<const cppast::cpp_function_template&>(e);
                    size_t needed = 0;
                    for(auto& p : tmpl.parameters())
                    {
                        if(p.name().empty()) continue;
                        pendingFunctionTemplateParams.push_back(p.name());
                        if(!hasDefaultArgument(p) || signatureUses(tmpl.function(), p.name()))
                            needed = pendingFunctionTemplateParams.size();
                    }
                    // Cython has no `U=*` on a function: `f[T, U]` would ask
                    // every caller for a U that C++ fills in.
                    pendingFunctionTemplateParams.resize(needed);
                }
                return true;
            }
            else if (e.kind() == cppast::cpp_entity_kind::language_linkage_t)
            {
                // `extern "C" { ... }` is a transparent container. Its members
                // belong to the enclosing `cdef extern from` block, so do NOT
                // change the indent level for it (otherwise its children get an
                // extra, header-less indent). Both enter and exit are ignored;
                // children are still visited.
                std::cout << "transparent language_linkage_t\n";
                return true;
            }
            else if (e.kind() == cppast::cpp_entity_kind::namespace_t &&
                     info.event == cppast::visitor_info::container_entity_enter)
            {
                // ENTER only: the visitor also fires this callback on the
                // container's EXIT event, and pushing there doubled every
                // namespace ("pcl::traits::traits") once the exit-pop below
                // stopped the old drain from absorbing the duplicates.
                std::cout << "namespace_t";
                std::cout << "\n";

                // cast to cpp_namespace
                auto& ns = static_cast<const cppast::cpp_namespace&>(e);
                // print whether or not it is inline
                if (ns.is_inline())
                {
                    // inline 関数?
                    // fout_pxd << " [inline]";
                }

                namespaceStack.push(e.name());
                // 非破壊の記録（宣言から修飾子を除去するため）。
                currentNamespaceNames.push_back(e.name());
                // Entities inside this namespace need their own extern-from
                // header (nested namespace, or a namespace re-opened after
                // one closed).
                container_start = true;
                // fout_pxd << '\n';
            }
            else if (info.event == cppast::visitor_info::container_entity_exit)
            {
                std::cout << "container_entity_exit";
                std::cout << "\n";

                // Leaving a namespace: retract it from both records so
                // following siblings are qualified by the OUTER scope only,
                // and re-arm the header emission — the next entity opens a
                // fresh `cdef extern from` block for that outer scope.
                if(e.kind() == cppast::cpp_entity_kind::namespace_t)
                {
                    if(!currentNamespaceNames.empty() &&
                       currentNamespaceNames.back() == e.name())
                        currentNamespaceNames.pop_back();
                    if(!namespaceStack.empty() && namespaceStack.top() == e.name())
                        namespaceStack.pop();
                    container_start = true;
                }
                else
                {
                    // namespace 内に複数のクラス/構造体が定義されている場合を考慮
                    // クラス/構造体を１つずつ管理する？
                    // A namespace exit must NOT decrement: namespaces never
                    // incremented indent (the extern-from block header is the
                    // indent provider). Before the enter-only guard above,
                    // namespace exits re-entered the namespace_t branch and
                    // never reached this decrement — keep that behavior.
                    indentCount--;
                    if((e.kind() == cppast::cpp_entity_kind::class_t ||
                        e.kind() == cppast::cpp_entity_kind::class_template_t) &&
                       !classCtxStack.empty())
                    {
                        isClass = classCtxStack.back().first;
                        isClassAccessPublic = classCtxStack.back().second;
                        classCtxStack.pop_back();
                    }
                }
                std::cout << "indentCount: ";
                std::cout << indentCount;
                std::cout << "\n";

                // カウントダウン?
                node_continue = false;
            }
            else
            {
                // 階層情報の検索
                if (info.last_child)
                {
                    // 1階層目?
                    if (info.event == cppast::visitor_info::container_entity_enter)
                    {
                        // 階層変化あり(class 内の class/struct/union 定義で発生?)
                        std::cout << "(last_child)container_entity_enter";
                        std::cout << "\n";

                        // indentCount++;
                        isIndentCountUp = true;
                        std::cout << "indentCount: ";
                        std::cout << indentCount;
                        std::cout << "\n";

                        // カウントアップ?
                        node_continue = true;
                    }
                    else if(info.event == cppast::visitor_info::leaf_entity)
                    {
                        // 階層変化なし(enum 等の終端?)
                        // fout_pxd << "leaf_entity";
                        std::cout << "(last_child)leaf_entity";
                        std::cout << "\n";
                        node_continue = false;
                    }

                    // 開始端?(階層+1)
                    // out << "+-";
                }
                else
                {
                    if (info.event == cppast::visitor_info::container_entity_enter)
                    {
                        // 階層変化あり(class 定義とかがメイン?)
                        std::cout << "main? container_entity_enter";
                        std::cout << "\n";

                        // indentCount++;
                        isIndentCountUp = true;
                        std::cout << "indentCount: ";
                        std::cout << indentCount;
                        std::cout << "\n";

                        // カウントアップ?
                        node_continue = true;
                    }
                    else if(info.event == cppast::visitor_info::leaf_entity)
                    {
                        // 階層変化なし(enum/class 内検索途中経過? 1行～数行単位の処理、関数/変数/マクロ定義が対象?)
                        // クラス内関数/変数も同様?
                        std::cout << "main? leaf_entity";
                        std::cout << "\n";
                        // node_continue = true;
                    }
                    else
                    {
                        std::cout << "container other?";
                        std::cout << "\n";
                    }

                    // 階層継続?
                    // out << "|-";
                }

                // Emit the namespace header before the FIRST namespaced entity,
                // whether it is a container (class/enum) or a leaf (a free
                // function/variable). Doing it here (idempotent: guarded by
                // container_start) covers all four enter/leaf x last/non-last
                // branches above — otherwise a namespace whose first child is a
                // free function would place that function in the file-level
                // (non-namespaced) extern block and link against ::fn.
                emitNamespaceHeader();
                recordBases(e);

                // #62: save the enclosing class's kind/access state before a
                // nested class/struct overwrites it; the matching exit above
                // restores it. The templated inner class_t never gets here
                // (skipped with both events), so pushes and pops pair up.
                if(info.event == cppast::visitor_info::container_entity_enter &&
                   (e.kind() == cppast::cpp_entity_kind::class_t ||
                    e.kind() == cppast::cpp_entity_kind::class_template_t))
                    classCtxStack.push_back({isClass, isClassAccessPublic});

                // print_entity(out, e);
                // autopxd_entity(out, e);
                // AutoPxd に専用の関数を用意する。(そっちの方が対処が楽なため)
                autopxd_entity2(e, refLines, tmpPxdNode);
            }

            if(node_continue == false)
            {
                // enum/class 定義の終端に到達したのでいったん書き出す。
                // TODO: NodeType の判断を行うタイミングは?
                // container_entity_enter のタイミングで実行?
                PxdNode* enumNode = new EnumPxdNode("", refLines);
                refNodes.push_back(enumNode);
                refLines = {};
                node_continue = true;
            }

            if(isIndentCountUp)
            {
                indentCount++;
                isIndentCountUp = false;
            }

            return true;
        });
        declStack.push_back(refNodes);

        std::cout << "write pxd";
        std::cout << "\n";

        // Collect everything into one buffer first so we can post-process it.
        std::string body;
        for(std::vector<PxdNode*>& stacksIt : declStack)
        {
            for (PxdNode* stackIt : stacksIt)
            {
                for(auto lines: stackIt->lines2())
                {
                    body += lines;
                }
            }
        }

        // libclang qualifies the members of an anonymous namespace (#65).
        myReplace(body, "(anonymous namespace)::", "");

        // Attach typedef names to unnamed enum/struct blocks:
        // `typedef struct { ... } Name;` emits an anonymous `cdef struct:` and
        // then a `\x03Name` marker. The name belongs to the block DIRECTLY
        // before the marker (#68: a queue of names used to be handed out in
        // order, so an unrelated `enum { K };` could receive it).
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(body);
            while(std::getline(iss, line)) lines.push_back(line);
            for(size_t i = 0; i < lines.size(); ++i)
            {
                const size_t p = lines[i].find_first_not_of(' ');
                if(p == std::string::npos || lines[i][p] != '\x03') continue;
                for(size_t j = i; j-- > 0;)
                {
                    const size_t q = lines[j].find_first_not_of(" \t");
                    if(q == std::string::npos || q > p || lines[j].empty()) continue;
                    std::string t = lines[j].substr(q);
                    while(!t.empty() && (t.back() == ' ' || t.back() == ':')) t.pop_back();
                    if(q == p && (t == "cdef enum" || t == "cdef struct" || t == "cdef union" ||
                                  t == "enum" || t == "struct" || t == "union"))
                    {
                        lines[j] = std::string(q, ' ') + t + " " + lines[i].substr(p + 1) + ":";
                        if(t[0] == 'c') typedefNamed.insert(lines[i].substr(p + 1));
                    }
                    break;
                }
                lines[i].clear();
            }
            body.clear();
            for(const auto& l : lines) { body += l; body += "\n"; }
        }

        // --namespace: drop every extern block the caller did not ask for.
        // A config entry states which namespace a pxd is FOR (python-pcl_skbuild
        // writes `namespaces = ["pcl::io"]` for pcd_io.h), and the Python
        // filter is an EXACT match on the block's full name — so "pcl" keeps
        // `namespace "pcl"` only, "pcl::io" keeps the nested block, and "" the
        // file-level one. This runs before import hoisting, and IMPORT LINES
        // ARE NEVER DROPPED: the emitter interleaves a `from ... cimport ...`
        // with whichever block happens to be open when the include or the
        // first reference is seen, not with the block that needs it — five of
        // python-pcl_skbuild's compat shims lost their `vector` / `string` /
        // `shared_ptr` cimport with the file-level block and stopped
        // compiling. Hoisting dedups, and an unused cimport is harmless.
        if(!allowedNamespaces.empty())
        {
            std::vector<std::string> lines;
            {
                std::string line;
                std::istringstream iss(body);
                while(std::getline(iss, line)) lines.push_back(line);
            }
            auto blockNamespace = [](const std::string& hdr) -> std::string {
                size_t k = hdr.find(" namespace \"");
                if(k == std::string::npos) return std::string();     // file-level
                size_t b = k + 12, e = hdr.find('"', b);
                return e == std::string::npos ? std::string() : hdr.substr(b, e - b);
            };
            auto isImportLine = [](const std::string& raw) {
                std::string t = raw;
                size_t k = t.find_first_not_of(" \t");
                t.erase(0, k == std::string::npos ? t.size() : k);
                return (t.rfind("from ", 0) == 0 &&
                        t.find(" cimport ") != std::string::npos)
                       || t.rfind("cimport ", 0) == 0;
            };
            bool keep = true;
            std::vector<std::string> matched;
            std::string filtered;
            for(size_t i = 0; i < lines.size(); ++i)
            {
                const std::string& l = lines[i];
                bool isImport = isImportLine(l);
                bool isHeader = l.rfind("cdef extern from", 0) == 0 &&
                                !l.empty() && l.back() == ':';
                if(isHeader)
                {
                    std::string ns = blockNamespace(l);
                    keep = std::find(allowedNamespaces.begin(), allowedNamespaces.end(), ns)
                           != allowedNamespaces.end();
                    // "matched" means a block with a BODY. The file-level
                    // header is written unconditionally at file start, and a
                    // namespace holding only a using-directive still gets
                    // one; both are dropped as empty further down, so
                    // counting them here made `--namespace ::` on a header
                    // with no file-level declaration -- and `--namespace x`
                    // on a re-export-only `x` -- silent (#61). Blank and
                    // import lines are not a body; the next other line is.
                    bool hasBody = false;
                    for(size_t j = i + 1; j < lines.size(); ++j)
                    {
                        if(lines[j].find_first_not_of(" \t") == std::string::npos) continue;
                        if(isImportLine(lines[j])) continue;
                        hasBody = lines[j][0] == ' ' || lines[j][0] == '\t';
                        break;
                    }
                    if(keep && hasBody &&
                       std::find(matched.begin(), matched.end(), ns) == matched.end())
                        matched.push_back(ns);
                }
                else if(!isImport && !l.empty() && l[0] != ' ' && l[0] != '\t')
                {
                    // Any other top-level line ends the block it followed.
                    // Imports are excluded from this reset ON PURPOSE: a
                    // multi-symbol include expansion (`<stdint.h>` -> eight
                    // `from libc.stdint cimport ...` lines) is one entity
                    // string whose continuation lines sit at column 0, and
                    // treating them as "top-level" re-enabled `keep` inside a
                    // DROPPED block, leaking the rest of that block with no
                    // header above it -- an indentation error at exit 0.
                    keep = true;
                }
                if(keep || isImport) { filtered += l; filtered += "\n"; }
            }
            body = filtered;
            // never silent: a --namespace that selected nothing is almost
            // certainly a typo (`pcl` for `pcl::io`), and the file would
            // otherwise come out empty but for the hoisted cimports.
            for(const auto& ns : allowedNamespaces)
                if(std::find(matched.begin(), matched.end(), ns) == matched.end())
                    std::cerr << "warning: --namespace '" << (ns.empty() ? "::" : ns)
                              << "' matched no extern block in this header\n";
        }

        // Cython requires `from ... cimport ...` / `cimport ...` at module
        // top-level, BEFORE any `cdef extern from` block. The per-entity emitter
        // interleaves them with the extern header, so hoist them: split the
        // buffer into lines, pull out the (de-duplicated, left-trimmed) import
        // lines, and emit them first followed by the remaining body.
        std::vector<std::string> importLines;
        std::vector<std::string> importedSymbols;
        // Every name a cimport line brings into scope. importedSymbols is the
        // DEDUP KEY (the last token, which is all the emitter ever produces);
        // this is the full set, because a caller's --extra_cimport may name
        // several (`cimport PointXYZ, Normal`) and the qualified-name pass
        // below has to know about all of them.
        std::vector<std::string> importedNames;
        auto recordImportedNames = [&importedNames](const std::string& imp) {
            size_t k = imp.rfind("cimport ");
            if(k == std::string::npos) return;
            std::string list = imp.substr(k + 8);
            size_t b = 0;
            while(b <= list.size())
            {
                size_t e = list.find(',', b);
                std::string name = list.substr(b, e == std::string::npos
                                                      ? std::string::npos
                                                      : e - b);
                size_t f = name.find_first_not_of(" \t");
                size_t l = name.find_last_not_of(" \t");
                if(f != std::string::npos)
                {
                    name = name.substr(f, l - f + 1);
                    // `cimport x as y` binds the ALIAS
                    size_t as = name.rfind(" as ");
                    if(as != std::string::npos) name = name.substr(as + 4);
                    if(!name.empty()) importedNames.push_back(name);
                }
                if(e == std::string::npos) break;
                b = e + 1;
            }
        };
        // --extra_cimport lines go in FIRST: the caller's statement of what a
        // sibling-header name means (`from PCLHeader cimport PCLHeader`) wins
        // the by-symbol dedup against anything the emitter derived.
        for(const auto& imp : extraCimports)
        {
            std::string symbol = imp.substr(imp.find_last_of(' ') + 1);
            if(std::find(importedSymbols.begin(), importedSymbols.end(), symbol)
                   == importedSymbols.end())
            {
                importedSymbols.push_back(symbol);
                importLines.push_back(imp);
                recordImportedNames(imp);
            }
        }
        std::string rest;
        {
            std::string line;
            std::istringstream iss(body);
            while(std::getline(iss, line))
            {
                // left-trim for the import test (a stray leading space can occur)
                std::string trimmed = line;
                while(!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t'))
                    trimmed.erase(trimmed.begin());

                bool isImport = (trimmed.rfind("from ", 0) == 0 &&
                                 trimmed.find(" cimport ") != std::string::npos)
                                || trimmed.rfind("cimport ", 0) == 0;
                if(isImport)
                {
                    std::string symbol = trimmed.substr(trimmed.find_last_of(' ') + 1);

                    // Drop bogus "import the module name itself" lines such as
                    // `from libc.string cimport string` / `from libc.time cimport
                    // time`: for C headers we don't have a curated symbol list
                    // for, the emitter falls back to importing the module
                    // basename, which is not an importable symbol. Detect symbol
                    // == leaf of a `libc.` module. NOTE: only `libc.` — for the
                    // C++ STL `from libcpp.string cimport string` is a *valid*
                    // import (string is a real symbol there), so it must stay.
                    bool bogus = false;
                    if(trimmed.rfind("from libc.", 0) == 0)
                    {
                        std::string mod = trimmed.substr(5);
                        mod = mod.substr(0, mod.find(' '));            // libc.string
                        std::string modLeaf = mod.substr(mod.find_last_of('.') + 1);
                        if(modLeaf == symbol) bogus = true;
                    }
                    else if(trimmed.rfind("from libcpp.", 0) == 0)
                    {
                        // Most libcpp modules DO export a self-named symbol
                        // (string, vector, map, pair...), so leaf == symbol is
                        // bogus only for the modules verified with the real
                        // cython compiler to export none — `<algorithm>` in
                        // pcl/PolygonMesh.h produced `from libcpp.algorithm
                        // cimport algorithm`, an unresolvable import.
                        static const char* noSelfSymbol[] = {
                            "algorithm", "cast", "functional", "limits",
                            "memory", "typeindex", "typeinfo", "utility"};
                        std::string mod = trimmed.substr(5);
                        mod = mod.substr(0, mod.find(' '));
                        std::string modLeaf = mod.substr(mod.find_last_of('.') + 1);
                        if(modLeaf == symbol)
                            for(const char* m : noSelfSymbol)
                                if(modLeaf == m) { bogus = true; break; }
                    }

                    // De-duplicate by the imported symbol (the last token): the
                    // same name (e.g. size_t) can be offered by two modules and
                    // importing it twice is a redefinition error in Cython.
                    if(!bogus &&
                       std::find(importedSymbols.begin(), importedSymbols.end(), symbol) == importedSymbols.end())
                    {
                        importedSymbols.push_back(symbol);
                        importLines.push_back(trimmed);
                        recordImportedNames(trimmed);
                    }
                }
                else
                {
                    rest += line;
                    rest += "\n";
                }
            }
        }

        // Drop empty `cdef extern from ...:` blocks. A header is empty when the
        // next non-blank line is not indented (i.e. another top-level statement
        // or another extern header). This happens for the file-level block when
        // every declaration actually lives in a `namespace` block.
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            std::string filtered;
            for(size_t i = 0; i < lines.size(); ++i)
            {
                bool isExternHeader =
                    lines[i].rfind("cdef extern from", 0) == 0 &&
                    !lines[i].empty() && lines[i].back() == ':';
                if(isExternHeader)
                {
                    // find next non-blank line
                    size_t j = i + 1;
                    while(j < lines.size() && lines[j].find_first_not_of(" \t") == std::string::npos)
                        j++;
                    bool hasBody = (j < lines.size()) &&
                                   (lines[j][0] == ' ' || lines[j][0] == '\t');
                    if(!hasBody)
                    {
                        // skip this header (and the blank lines after it)
                        i = j - 1;
                        continue;
                    }
                }
                filtered += lines[i];
                filtered += "\n";
            }
            rest = filtered;
        }

        // Drop redundant self-typedefs `ctypedef X X`. They arise from the C
        // idiom `typedef struct {...} X;` / `typedef enum {...} X;` after the
        // anonymous block has been named X above; `X` is already defined, so
        // re-typedef'ing it to itself is a redeclaration (Cython warns/errors).
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);
            std::string filtered;
            for(const auto& l : lines)
            {
                std::string s = l; size_t q = 0;
                while(q < s.size() && s[q] == ' ') q++;
                s = s.substr(q);
                // match "ctypedef <tok> <tok>" with both tokens identical
                bool drop = false;
                if(s.rfind("ctypedef ", 0) == 0)
                {
                    std::string a = s.substr(9);
                    // collapse internal spaces to compare the two words
                    std::istringstream ws(a);
                    std::string w1, w2, w3;
                    ws >> w1 >> w2;
                    if(!(ws >> w3) && !w1.empty() && w1 == w2)
                    {
                        // Exactly two identical words. In a class, `using Int
                        // = Json::Int;` looks the same but names another
                        // header's type; the last pass writes that out (#80).
                        const bool isDeclared = declaresType(rest, w1) ||
                            rest.find(" " + w1 + ":\n") != std::string::npos;
                        const std::string type = isDeclared ? "" : foreignType(w1);
                        drop = type.empty() || type == w1;
                    }
                }
                if(!drop)
                {
                    filtered += l;
                    filtered += "\n";
                }
            }
            rest = filtered;
        }

        // Flatten anonymous unions/structs into their enclosing record.
        // PCL's point types are unions of anonymous structs (SSE padding);
        // Cython cannot declare an unnamed nested record, but for extern
        // declarations only the member names/types matter — the real layout
        // always comes from the C++ header. So `cdef union :` / `cdef
        // struct :` headers are removed and their bodies dedented one level,
        // repeatedly, until no anonymous nested record remains.
        {
            auto indentOf = [](const std::string& s) -> int {
                int n = 0; while(n < (int)s.size() && s[n] == ' ') n++; return n;
            };
            bool changed = true;
            while(changed)
            {
                changed = false;
                std::vector<std::string> lines;
                std::string line;
                std::istringstream iss(rest);
                while(std::getline(iss, line)) lines.push_back(line);

                std::string filtered;
                for(size_t i = 0; i < lines.size(); ++i)
                {
                    std::string t = lines[i];
                    size_t p = 0; while(p < t.size() && t[p] == ' ') p++;
                    std::string body_t = t.substr(p);
                    // trailing-space tolerant match of an anonymous header
                    while(!body_t.empty() && body_t.back() == ' ') body_t.pop_back();
                    bool anonHeader =
                        body_t == "cdef union :" || body_t == "cdef union:" ||
                        body_t == "cdef struct :" || body_t == "cdef struct:" ||
                        body_t == "union :" || body_t == "union:" ||
                        body_t == "struct :" || body_t == "struct:";
                    // Still unnamed at namespace level: `struct {...} *P;` and
                    // `typedef struct {...} *P;` give the record no name, and
                    // its fields are not the namespace's.
                    if(anonHeader && p == 4)
                    {
                        size_t j = i + 1;
                        while(j < lines.size() &&
                              (lines[j].find_first_not_of(" \t") == std::string::npos ||
                               indentOf(lines[j]) > 4)) ++j;
                        filtered += "    # skipped: " + body_t.substr(0, body_t.find_last_not_of(" :") + 1) +
                                    " without a name  (Cython cannot declare it)\n";
                        i = j - 1;
                        changed = true;
                        continue;
                    }
                    // an anonymous header INSIDE a record (indent > 4): drop
                    // it and dedent its body one level. (Top-level anonymous
                    // typedef blocks are named by the pass above.)
                    if(anonHeader && (int)p >= 4)
                    {
                        int hdrIndent = (int)p;
                        size_t j = i + 1;
                        // find the body indent (first non-blank line)
                        while(j < lines.size() && lines[j].find_first_not_of(" \t") == std::string::npos)
                            j++;
                        int bodyIndent = (j < lines.size()) ? indentOf(lines[j]) : hdrIndent;
                        int shift = bodyIndent - hdrIndent;
                        if(shift <= 0) shift = 4;
                        for(j = i + 1; j < lines.size(); ++j)
                        {
                            if(lines[j].find_first_not_of(" \t") == std::string::npos)
                                continue;   // keep blank lines
                            if(indentOf(lines[j]) <= hdrIndent)
                                break;      // end of the anonymous body
                            lines[j] = lines[j].substr(shift);
                        }
                        changed = true;
                        continue;           // drop the header line itself
                    }
                    filtered += lines[i];
                    filtered += "\n";
                }
                rest = filtered;
            }
        }

        // Convert remaining template angle brackets to Cython's square
        // brackets EVERYWHERE (nested arguments and field declarations were
        // missed by the earlier per-site conversions): `vector<PointT>` ->
        // `vector[PointT]`, `shared_ptr[PointCloud<PointT>]` ->
        // `shared_ptr[PointCloud[PointT]]`. A '<' counts as a template
        // opener when directly preceded by an identifier character and not
        // part of an `operator<`/`operator<<` name; the matching '>' is
        // found by depth counting.
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            std::string filtered;
            for(auto& l : lines)
            {
                std::string t = l;
                size_t p0 = t.find_first_not_of(" \t");
                if(p0 == std::string::npos || t[p0] == '#')
                {
                    filtered += l + "\n";
                    continue;
                }
                std::vector<size_t> stack;
                for(size_t i = 0; i < t.size(); ++i)
                {
                    if(t[i] == '<')
                    {
                        bool identBefore = i > 0 &&
                            (std::isalnum((unsigned char)t[i-1]) || t[i-1] == '_');
                        bool isOperator = i >= 8 &&
                            t.compare(i - 8, 8, "operator") == 0;
                        if(identBefore && !isOperator)
                            stack.push_back(i);
                    }
                    else if(t[i] == '>' && !stack.empty())
                    {
                        t[stack.back()] = '[';
                        t[i] = ']';
                        stack.pop_back();
                    }
                }
                filtered += t + "\n";
            }
            rest = filtered;
        }

        // Skip declarations Cython cannot express, keeping the rest of the
        // file valid (the previous behavior emitted them verbatim and the
        // whole .pxd failed to compile — draco's status.h operator<<):
        //   - std iostream types: Cython ships no libcpp.ostream/istream, so
        //     any signature touching them is un-declarable (curate via manual
        //     edit or a substitution when really needed)
        //   - rvalue references (T&&): move ctors/assignment are not callable
        //     from Cython and only produce parser warnings/noise
        // Each dropped line is kept as a comment for auditability.
        // C++ DEFAULT ARGUMENTS expand into overloads.
        //
        // A pxd cannot carry a default: `bool binary_mode=false` is a syntax
        // error, and `=*` — the .pyx spelling — is rejected inside `cdef
        // extern` too (probed against the compiler; it is only for template
        // parameter defaults). The libclang emitter answers this by emitting
        // one declaration per callable arity, and so does this pass, so a
        // caller can still omit the defaulted arguments.
        {
            std::vector<std::string> lines;
            {
                std::string line;
                std::istringstream iss(rest);
                while(std::getline(iss, line)) lines.push_back(line);
            }
            std::vector<std::string> out;
            for(const auto& l : lines)
            {
                std::string t = l;
                size_t ind = 0;
                while(ind < t.size() && (t[ind]==' '||t[ind]=='\t')) ++ind;
                std::string body = t.substr(ind);
                if(body.empty() || body[0]=='#' || body.back()==':' ||
                   body.rfind("ctypedef",0)==0 || body.rfind("cdef ",0)==0 ||
                   body.rfind("from ",0)==0 || body.rfind("cimport ",0)==0)
                { out.push_back(l); continue; }
                size_t open_ = findParamListOpen(body);
                if(open_ == std::string::npos) { out.push_back(l); continue; }
                // matching close paren of the parameter list
                int depth = 0; size_t close_ = std::string::npos;
                for(size_t i = open_; i < body.size(); ++i)
                {
                    if(body[i]=='"' || body[i]=='\'') { i = endOfLiteral(body, i); continue; }
                    if(body[i]=='(') depth++;
                    else if(body[i]==')') { if(--depth==0) { close_=i; break; } }
                }
                if(close_ == std::string::npos) { out.push_back(l); continue; }
                std::string head = body.substr(0, open_ + 1);
                std::string tail = body.substr(close_);          // ") nogil const"
                std::string params = body.substr(open_ + 1, close_ - open_ - 1);
                // split on TOP-LEVEL commas
                std::vector<std::string> parts;
                {
                    int d = 0; size_t b = 0;
                    for(size_t i = 0; i <= params.size(); ++i)
                    {
                        if(i == params.size() || (params[i]==',' && d==0))
                        { parts.push_back(params.substr(b, i-b)); b = i+1; }
                        else if(params[i]=='"'||params[i]=='\'') i = endOfLiteral(params, i);
                        else if(params[i]=='('||params[i]=='['||params[i]=='<'||params[i]=='{') d++;
                        else if(params[i]==')'||params[i]==']'||params[i]=='>'||params[i]=='}') { if(d) d--; }
                    }
                }
                // strip a top-level default from each part; note the first one
                size_t firstDefault = parts.size();
                for(size_t i = 0; i < parts.size(); ++i)
                {
                    int d = 0;
                    for(size_t k = 0; k < parts[i].size(); ++k)
                    {
                        char c = parts[i][k];
                        if(c=='('||c=='['||c=='<') d++;
                        else if(c==')'||c==']'||c=='>') { if(d) d--; }
                        else if(c=='=' && d==0)
                        {
                            // the first `=` of a parameter is its default,
                            // glued to an unnamed declarator or not: `T*=0`
                            parts[i] = parts[i].substr(0, k);
                            while(!parts[i].empty() &&
                                  (parts[i].back()==' '||parts[i].back()=='\t'))
                                parts[i].pop_back();
                            if(i < firstDefault) firstDefault = i;
                            break;
                        }
                    }
                }
                if(firstDefault == parts.size()) { out.push_back(l); continue; }
                for(size_t n = firstDefault; n <= parts.size(); ++n)
                {
                    std::string joined;
                    for(size_t i = 0; i < n; ++i)
                    {
                        if(i) joined += ",";
                        joined += parts[i];
                    }
                    // a trailing empty parameter list must not keep a stray space
                    size_t f = joined.find_first_not_of(" \t");
                    joined = (f == std::string::npos) ? "" : joined.substr(f);
                    out.push_back(std::string(ind, ' ') + head + joined + tail);
                }
            }
            rest.clear();
            for(const auto& l : out) { rest += l; rest += "\n"; }
        }

        // NOTE ON ORDER: this runs BEFORE the qualified-name and skip passes.
        // A default value can be the only place a `::` appears
        // (`float lo = -std::numeric_limits<float>::max()`), and the skip pass
        // would then comment out a declaration whose parameter types are all
        // perfectly expressible — the default text it tripped on is deleted
        // right here.
        // Resolve QUALIFIED names that name another namespace's types.
        //
        // stripNamespaceQualifiers removes the namespaces being emitted, not
        // names imported from elsewhere, so a shim in `pclcompat` whose
        // signatures mention `pcl::CropBox` emitted `pcl::CropBox[pcl::PointXYZ]`
        // — `::` is not Cython, and the whole file failed to compile. This is
        // the C++-shim case the Python implementation resolves through the
        // cimport: Cython has no qualification for a cimported name, so the
        // cimport IS the statement of what the bare name means. A qualified
        // name whose TAIL was cimported (including via --extra_cimport), or
        // that this file declares under that qualifier, becomes that bare name;
        // an unknown tail is left alone for the skip pass below to comment
        // out with a reason, never silently mangled.
        {
            rest = resolveTypename(rest);
            const std::vector<std::string>& knownNames = importedNames;
            std::vector<std::string> lines;
            {
                std::string line;
                std::istringstream iss(rest);
                while(std::getline(iss, line)) lines.push_back(line);
            }
            // Names declared HERE are equally usable bare, but only under
            // the namespace that declares them (#74): `std::exception` is not
            // the library's own `exception`, nor `typename Cloud::Ptr` the
            // Ptr of the class at hand.
            std::vector<std::pair<std::string, std::string>> declaredNames;
            std::string ns;
            for(const auto& l : lines)
            {
                std::string t = l;
                if(t.rfind("cdef extern from", 0) == 0)
                {
                    size_t k = t.find(" namespace \"");
                    ns.clear();
                    if(k != std::string::npos)
                        ns = t.substr(k + 12, t.find('"', k + 12) - k - 12);
                    continue;
                }
                if(t.rfind("    ", 0) != 0 || t.size() < 5 || t[4] == ' ')
                    continue;                      // a member, not of a namespace
                size_t p0 = 0; while(p0 < t.size() && t[p0] == ' ') p0++;
                t = t.substr(p0);
                // a `ctypedef <anything> NAME` binds its LAST token, and a
                // union declares a usable name like a struct does; missing
                // both meant a locally-declared type could be reported as
                // unresolvable and dropped.
                if(t.rfind("ctypedef ", 0) == 0)
                {
                    size_t e = t.size();
                    const size_t fp = t.find("(*");
                    if(fp != std::string::npos)             // int (*name)(...)
                        e = t.find(')', fp) == std::string::npos ? e : t.find(')', fp);
                    else
                        while(e > 0 && t[e-1] == ']') e = t.rfind('[', e - 1);  // name[3]
                    while(e > 0 && !(std::isalnum((unsigned char)t[e-1]) || t[e-1]=='_')) e--;
                    size_t b = e;
                    while(b > 0 && (std::isalnum((unsigned char)t[b-1]) || t[b-1]=='_')) b--;
                    if(e > b) declaredNames.push_back({ns, t.substr(b, e - b)});
                    continue;
                }
                static const char* heads[] = { "cdef cppclass ", "cdef struct ",
                                               "cdef enum ", "cdef union ",
                                               "cppclass ", "struct ", "enum ",
                                               "union " };
                for(const char* h : heads)
                {
                    size_t hl = std::char_traits<char>::length(h);
                    if(t.compare(0, hl, h) != 0) continue;
                    size_t b = hl, e = b;
                    while(e < t.size() &&
                          (std::isalnum((unsigned char)t[e]) || t[e] == '_')) e++;
                    if(e > b) declaredNames.push_back({ns, t.substr(b, e - b)});
                    break;
                }
            }

            auto isDeclaredIn = [&](std::string scope, const std::string& name) {
                if(scope.rfind("::", 0) == 0) scope.erase(0, 2);
                for(const auto& d : declaredNames)
                    if(d.second == name && !scope.empty() &&
                       (d.first == scope ||
                        (d.first.size() > scope.size() + 2 &&
                         d.first.compare(d.first.size() - scope.size() - 2, std::string::npos,
                                         "::" + scope) == 0)))
                        return true;
                return false;
            };
            auto isIdentChar = [](char c) {
                return std::isalnum((unsigned char)c) || c == '_';
            };
            for(auto& l : lines)
            {
                // the extern header's `namespace "a::b"` string is not a type
                if(l.find("cdef extern from") != std::string::npos) continue;
                size_t pos;
                while((pos = l.find("::")) != std::string::npos)
                {
                    // widen left over `A::B::` chains (and a leading global `::`)
                    size_t start = pos;
                    for(;;)
                    {
                        size_t b = start;
                        while(b > 0 && isIdentChar(l[b - 1])) b--;
                        if(b >= 2 && l.compare(b - 2, 2, "::") == 0) { start = b - 2; continue; }
                        start = b;
                        break;
                    }
                    // No qualifier NAME precedes the `::` — it qualifies an
                    // expression, as in a dependent name (`vector[int]::iterator`
                    // once the angle->square pass has run). Deleting it there
                    // would glue the tail onto the previous token and emit
                    // silently broken text, so leave it for the skip pass.
                    bool leadingSegment = start < pos;
                    // the tail is the identifier after the LAST `::`
                    size_t last = pos;
                    size_t scan = pos;
                    while(true)
                    {
                        size_t e = scan + 2;
                        while(e < l.size() && isIdentChar(l[e])) e++;
                        if(e + 1 < l.size() && l.compare(e, 2, "::") == 0)
                        { last = e; scan = e; continue; }
                        last = scan;
                        break;
                    }
                    size_t tb = last + 2, te = tb;
                    while(te < l.size() && isIdentChar(l[te])) te++;
                    std::string tail = l.substr(tb, te - tb);
                    if(leadingSegment && !tail.empty() &&
                       (std::find(knownNames.begin(), knownNames.end(), tail)
                            != knownNames.end() ||
                        isDeclaredIn(l.substr(start, last - start), tail)))
                    {
                        l = l.substr(0, start) + tail + l.substr(te);
                        continue;
                    }
                    // Unknown tail: leave it for the skip pass. Rewrite the
                    // separator so this loop terminates, using a marker the
                    // skip pass recognises and no C++ name can contain.
                    l = l.substr(0, last) + "\x01" + l.substr(last + 2);
                }
                // restore any unresolved qualifier for the skip pass's message
                for(size_t i = 0; i < l.size(); ++i)
                    if(l[i] == '\x01') { l.replace(i, 1, "::"); ++i; }
            }
            rest.clear();
            for(const auto& l : lines) { rest += l; rest += "\n"; }
        }

        {
            auto hasIdentFrom = [](const std::string& s,
                                   const char* const* deny, size_t n) -> bool {
                size_t i = 0;
                while(i < s.size())
                {
                    if(std::isalpha((unsigned char)s[i]) || s[i] == '_')
                    {
                        size_t b = i;
                        while(i < s.size() &&
                              (std::isalnum((unsigned char)s[i]) || s[i] == '_'))
                            i++;
                        std::string tok = s.substr(b, i - b);
                        for(size_t d = 0; d < n; ++d)
                            if(tok == deny[d]) return true;
                    }
                    else i++;
                }
                return false;
            };
            static const char* denyIostream[] = {
                "ostream", "istream", "iostream", "wostream", "wistream",
                "basic_ostream", "basic_istream", "streambuf",
                "ofstream", "ifstream", "fstream", "stringstream",
                "ostringstream", "istringstream"};
            // std types Cython ships no libcpp module for (pcl/point_types.h
            // carries a std::bitset member).
            static const char* denyNoModule[] = { "bitset", "char8_t", "char16_t", "char32_t" };
            auto hasDeniedIdent = [&](const std::string& s) -> bool {
                return hasIdentFrom(s, denyIostream,
                                    sizeof(denyIostream) / sizeof(*denyIostream));
            };
            // Operator overloads Cython cannot express: the compound
            // assignments and `->` (pcl/PolygonMesh.h concatenates with
            // `operator+=`; plain `operator+` stays supported).
            auto hasDeniedOperator = [](const std::string& s) -> bool {
                static const char* denyOps[] = {
                    "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                    "<<=", ">>=", "->"};
                size_t pos = s.find("operator");
                while(pos != std::string::npos)
                {
                    size_t k = pos + 8;
                    while(k < s.size() && s[k] == ' ') k++;
                    // longest match first so `<<=` is not read as `<<`
                    for(const char* op : denyOps)
                    {
                        size_t len = std::char_traits<char>::length(op);
                        if(s.compare(k, len, op) == 0)
                        {
                            // `->` must not match a lone `-`; compound ops end
                            // in `=`, so require the NEXT char not extend the
                            // token into a supported operator (`-` vs `->`).
                            if(op[len - 1] == '=' || s.compare(k, 2, "->") == 0)
                                return true;
                        }
                    }
                    for(const char* op : {"&&", "||", "<=>", "\"\""})
                        if(s.compare(k, std::char_traits<char>::length(op), op) == 0)
                            return true;
                    for(const char* op : {"new", "delete", "co_await"})
                    {
                        const size_t len = std::char_traits<char>::length(op);
                        if(k > pos + 8 && s.compare(k, len, op) == 0 &&
                           (k + len >= s.size() || !isNameChar(s[k + len])))
                            return true;
                    }
                    pos = s.find("operator", pos + 8);
                }
                return false;
            };

            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            // `array[...]` may also be a class of this header or a cimport.
            bool arrayIsKnown =
                std::find(importedNames.begin(), importedNames.end(), "array") != importedNames.end() ||
                rest.find("cppclass array[") != std::string::npos ||
                rest.find("struct array[") != std::string::npos;
            for(const auto& sub : typemapSubstitutions)
                arrayIsKnown = arrayIsKnown || sub.find("array") != std::string::npos;

            std::string filtered;
            for(const auto& l : lines)
            {
                std::string t = l;
                size_t p = 0; while(p < t.size() && t[p] == ' ') p++;
                std::string lead = t.substr(0, p);
                std::string body_t = t.substr(p);
                // #80: `other::index_t`, a typedef of a type Cython has
                if(!body_t.empty() && body_t[0] != '#' && body_t.back() != ':')
                    for(size_t q = body_t.find("::"); q != std::string::npos; q = body_t.find("::", q))
                    {
                        auto part = [&](size_t i) { return isNameChar(body_t[i]) || body_t[i] == ':'; };
                        size_t b = q; while(b > 0 && part(b - 1)) --b;
                        size_t e = q; while(e < body_t.size() && part(e)) ++e;
                        q = e;
                        std::string name = body_t.substr(b, e - b);
                        if(name.rfind("::", 0) == 0) name.erase(0, 2);
                        const std::string type = foreignType(name);
                        if(type.empty() || type.find("std::") != std::string::npos ||
                           (e < body_t.size() && (body_t[e] == '[' || body_t[e] == '.')))
                            continue;
                        replaceType(body_t, b, e, type);
                        q = b;
                    }
                bool isBlockHeader = !body_t.empty() && body_t.back() == ':';
                const char* why = nullptr;
                if(!isBlockHeader && !body_t.empty())
                {
                    if(body_t.rfind("#", 0) != 0 && hasDeniedIdent(body_t))
                        why = "std iostreams have no Cython libcpp module";
                    else if(body_t.rfind("#", 0) != 0 &&
                            hasIdentFrom(body_t, denyNoModule,
                                         sizeof(denyNoModule) / sizeof(*denyNoModule)))
                        why = "no Cython libcpp module for this std type";
                    else if(body_t.rfind("#", 0) != 0 && !arrayIsKnown &&
                            usesTemplate(body_t, "array"))
                        why = "std::array takes a non-type template argument";
                    else if(body_t.rfind("#", 0) != 0 && hasDeniedOperator(body_t))
                        why = "operator overload not supported in Cython";
                    else if(body_t.rfind("ctypedef *", 0) == 0 ||
                            body_t.rfind("ctypedef &", 0) == 0 ||
                            body_t.rfind("ctypedef const *", 0) == 0)
                        why = "a typedef of an unnamed type";
                    else if(body_t.find("&&") != std::string::npos)
                        why = "rvalue references not supported in Cython";
                    else if(body_t.rfind("#", 0) != 0 &&
                            body_t.find("::") != std::string::npos)
                        why = "qualified name from another namespace does not "
                              "resolve (cimport it, e.g. --extra_cimport)";
                }
                if(why)
                {
                    // Its decorator goes too, or the next method takes it.
                    const std::string decorator = lead + "@staticmethod\n";
                    if(filtered.size() >= decorator.size() &&
                       filtered.compare(filtered.size() - decorator.size(),
                                        decorator.size(), decorator) == 0)
                        filtered.erase(filtered.size() - decorator.size());
                    filtered += lead + "# skipped: " + body_t + "  (" + why + ")\n";
                    continue;
                }
                filtered += lead + body_t;
                filtered += "\n";
            }
            rest = filtered;
        }

        // Insert `pass` into otherwise-empty blocks. An opaque/forward-declared
        // struct (`struct mz_internal_state;`) yields a `cdef struct X:` header
        // with no members; Cython requires a body. If a line ends with ':' and
        // the next non-blank line is not more deeply indented, append an
        // indented `pass`. (extern-from headers were already dropped above, so
        // this targets struct/cppclass/enum bodies.)
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            auto indentOf = [](const std::string& s) -> int {
                int n = 0; while(n < (int)s.size() && s[n] == ' ') n++; return n;
            };

            std::string filtered;
            for(size_t i = 0; i < lines.size(); ++i)
            {
                filtered += lines[i];
                filtered += "\n";

                std::string t = lines[i];
                while(!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
                if(!t.empty() && t.back() == ':')
                {
                    int hdrIndent = indentOf(lines[i]);
                    size_t j = i + 1;
                    while(j < lines.size() && lines[j].find_first_not_of(" \t") == std::string::npos)
                        j++;
                    bool hasBody = (j < lines.size()) && indentOf(lines[j]) > hdrIndent;
                    if(!hasBody)
                    {
                        filtered += std::string(hdrIndent + 4, ' ') + "pass\n";
                    }
                }
            }
            rest = filtered;
        }

        // Promote a `cdef struct` whose body contains member typedefs to
        // `cdef cppclass`: Cython rejects `ctypedef` inside a struct body but
        // accepts it inside a cppclass, and a struct carrying member typedefs
        // is necessarily C++ (the construct does not exist in C), so the
        // promotion is safe. This is what pcl/PCLHeader.h looks like
        // (`typedef std::shared_ptr<PCLHeader> Ptr;` inside a struct) and it
        // mirrors what the Python implementation emits for that header.
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            auto indentOf = [](const std::string& s) -> int {
                int n = 0; while(n < (int)s.size() && s[n] == ' ') n++; return n;
            };

            static const std::string structKw = "cdef struct ";
            for(size_t i = 0; i < lines.size(); ++i)
            {
                int p = indentOf(lines[i]);
                std::string body_t = lines[i].substr(p);
                while(!body_t.empty() && (body_t.back() == ' ' || body_t.back() == '\t'))
                    body_t.pop_back();
                if(body_t.rfind(structKw, 0) != 0 || body_t.empty() || body_t.back() != ':')
                    continue;

                // A TEMPLATE struct header (`cdef struct Box[T]:` — the #33
                // angle->square pass has already run) is C++-only too, and
                // Cython rejects template parameters on `cdef struct`; promote
                // it regardless of what the body holds.
                bool isTemplateHeader =
                    body_t.find('[') != std::string::npos;

                bool hasMemberTypedef = false;
                bool hasMethod = false;
                bool hasNestedType = false;
                for(size_t j = i + 1; j < lines.size(); ++j)
                {
                    if(lines[j].find_first_not_of(" \t") == std::string::npos)
                        continue;                       // blank line: still in body
                    if(indentOf(lines[j]) <= p)
                        break;                          // dedent: body ended
                    std::string t = lines[j].substr(indentOf(lines[j]));
                    if(t.rfind("ctypedef ", 0) == 0) { hasMemberTypedef = true; break; }
                    // #62: a NESTED TYPE makes the struct C++-only as well — a
                    // `cdef struct` body admits fields only, cython rejects a
                    // `struct Nested:` inside it. Either spelling of the
                    // nested header counts (the `cdef` is stripped below).
                    {
                        std::string nt = t;
                        while(!nt.empty() && (nt.back() == ' ' || nt.back() == '\t'))
                            nt.pop_back();
                        static const char* nestedHeads[] = {
                            "cdef struct ", "cdef enum ", "cdef enum:", "cdef cppclass ",
                            "cdef union ", "struct ", "enum ", "enum:", "cppclass ", "union " };
                        if(!nt.empty() && nt.back() == ':')
                            for(const char* h : nestedHeads)
                                if(nt.rfind(h, 0) == 0) { hasNestedType = true; break; }
                    }
                    // A METHOD makes the struct C++-only too, and Cython
                    // rejects a `const`-qualified method inside `cdef struct`
                    // (`Ops operator+(...) nogil const`, silently broken
                    // before). A function-pointer FIELD also carries parens —
                    // `int (*cb)(int)` — so require the paren NOT be `(*`.
                    // Comments, nested block headers and enum members don't
                    // carry parens at all.
                    while(!t.empty() && (t.back() == ' ' || t.back() == '\t'))
                        t.pop_back();
                    if(t.rfind("#", 0) != 0 && (t.empty() || t.back() != ':'))
                    {
                        size_t paren = t.find('(');
                        if(paren != std::string::npos &&
                           t.compare(paren, 2, "(*") != 0)
                            hasMethod = true;
                    }
                }
                if(hasMemberTypedef || isTemplateHeader || hasMethod || hasNestedType)
                {
                    lines[i] = std::string(p, ' ') + "cdef cppclass " +
                               body_t.substr(structKw.size());
                    // Nested declarations inside a cppclass drop the `cdef`
                    // keyword (a nested `cdef enum X:` is a syntax error —
                    // pcl/PCLPointField.h's PointFieldTypes). Strip it from
                    // any deeper block header in the promoted body.
                    for(size_t j = i + 1; j < lines.size(); ++j)
                    {
                        if(lines[j].find_first_not_of(" \t") == std::string::npos)
                            continue;
                        int ind = indentOf(lines[j]);
                        if(ind <= p) break;
                        std::string bt = lines[j].substr(ind);
                        std::string btTrim = bt;
                        while(!btTrim.empty() &&
                              (btTrim.back() == ' ' || btTrim.back() == '\t'))
                            btTrim.pop_back();
                        if(!btTrim.empty() && btTrim.back() == ':' &&
                           bt.rfind("cdef ", 0) == 0)
                            lines[j] = std::string(ind, ' ') + bt.substr(5);
                    }
                }
            }

            // #62: every block header BELOW the extern-block level drops
            // `cdef`, not only those inside a promoted struct: `cdef struct
            // In:` under a `cdef cppclass K:` is a cython syntax error
            // (`Expected an identifier, found 'cdef'`). The enum emitter
            // already omitted it inside a class, but the record emitters
            // never did. Block bodies sit at four spaces; anything deeper
            // is nested.
            for(size_t i = 0; i < lines.size(); ++i)
            {
                int p = indentOf(lines[i]);
                if(p <= 4) continue;
                std::string t = lines[i].substr(p);
                while(!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
                if(t.empty() || t.back() != ':' || t.rfind("cdef ", 0) != 0) continue;
                lines[i] = std::string(p, ' ') + t.substr(5);
            }

            rest.clear();
            for(const auto& l : lines) { rest += l; rest += "\n"; }
        }

        // Drop initializers on record fields AND on namespace-scope variables
        // (`const bool PCAP_REPLAY = true;` came out as `bool PCAP_REPLAY=true`,
        // an undeclared name to Cython; an int passed with only a warning).
        // Fields first: PCL's structs use
        // C++11 in-class initializers (`std::uint32_t seq = 0`) and the field
        // emitter carries them through as `uint32_t seq=0`, which Cython
        // rejects inside a `cdef struct` / `cdef cppclass`. Truncate at the
        // first top-level `=`. Only lines inside a record body, or directly in
        // an extern block, are touched — enum members (`RED = 0`) keep their values, and method declarations
        // (any line containing a parenthesis) are left alone.
        {
            std::vector<std::string> lines;
            std::string line;
            std::istringstream iss(rest);
            while(std::getline(iss, line)) lines.push_back(line);

            auto indentOf = [](const std::string& s) -> int {
                int n = 0; while(n < (int)s.size() && s[n] == ' ') n++; return n;
            };

            // innermost open blocks: (indent, isRecord)
            std::vector<std::pair<int, bool>> blockStack;
            for(auto& l : lines)
            {
                if(l.find_first_not_of(" \t") == std::string::npos)
                    continue;                           // blank line keeps context
                int ind = indentOf(l);
                while(!blockStack.empty() && blockStack.back().first >= ind)
                    blockStack.pop_back();

                std::string t = l.substr(ind);
                while(!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();

                if(!t.empty() && t.back() == ':' && t.rfind("cdef extern from", 0) != 0)
                {
                    // (a nested header has lost its `cdef` by now)
                    const std::string h = t.rfind("cdef ", 0) == 0 ? t.substr(5) : t;
                    bool isRecord = h.rfind("struct ", 0) == 0 ||
                                    h.rfind("cppclass ", 0) == 0 ||
                                    h.rfind("ctypedef struct ", 0) == 0 ||
                                    h.rfind("union ", 0) == 0;
                    // enums (`cdef enum X:` / class-nested `enum X:`) push a
                    // non-record block so their members keep `= value`.
                    blockStack.push_back({ind, isRecord});
                    continue;
                }

                // directly in an extern block: indented, no inner block open
                // (the extern header itself is never pushed)
                bool atExternLevel = blockStack.empty() && ind > 0;
                bool inRecord = !blockStack.empty() && blockStack.back().second;
                if((!inRecord && !atExternLevel) || t.rfind("#", 0) == 0 ||
                   t.rfind("ctypedef ", 0) == 0)
                    continue;

                // Cython has no `constexpr`: a constexpr VARIABLE is a const
                // one, and on a function the word just goes. The first of
                // `(` and `=` tells them apart.
                static const std::string cexpr = "constexpr ";
                if(t.rfind(cexpr, 0) == 0)
                {
                    t = t.substr(cexpr.size());
                    const auto stop = t.find_first_of("(=");
                    const bool isFunction = stop != std::string::npos && t[stop] == '(';
                    if(!isFunction && t.rfind("const ", 0) != 0) t = "const " + t;
                    l = std::string(ind, ' ') + t;
                }

                // truncate at the first `=` outside [] (template args carry none
                // today, but stay safe) and re-trim the field text. A `(`
                // BEFORE that `=` means the line is a signature (method or
                // function pointer) whose `=` is a default argument — leave it
                // alone; a `(` AFTER it is just part of the initializer
                // expression (`int z = int(3)`), which still truncates.
                int depth = 0;
                for(size_t k = 0; k < t.size(); ++k)
                {
                    if(t[k] == '[') depth++;
                    else if(t[k] == ']') depth--;
                    else if(t[k] == '(')
                    {
                        // `int(* f)(int)=nullptr` is a variable all the same:
                        // step over the declarator and its parameter list.
                        if(k + 1 >= t.size() || (t[k + 1] != '*' && t[k + 1] != '&'))
                            break;
                        const size_t closing = t.find(')', k);
                        // `double(* rows)[2]=grid`: dimensions, not parameters
                        if(closing != std::string::npos && closing + 1 < t.size() &&
                           t[closing + 1] == '[')
                        {
                            k = closing;
                            continue;
                        }
                        size_t params = t.find('(', closing);
                        if(params == std::string::npos) break;
                        int parens = 0;
                        for(k = params; k < t.size(); ++k)
                        {
                            if(t[k] == '(') ++parens;
                            else if(t[k] == ')' && --parens == 0) break;
                        }
                    }
                    else if(t[k] == '=' && depth == 0)
                    {
                        // Only a LONE `=` is an initializer. The `=` inside an
                        // operator NAME reaches this scan before any `(`
                        // (`bool operator>=(...)`), and truncating there once
                        // emitted a silently-broken `bool operator>`. Compound
                        // tokens (`==`, `<=`, `>=`, `!=`, second char of `==`)
                        // and a preceding `operator` word (copy assignment,
                        // `Cmp& operator=(...)`) mark a signature: leave the
                        // whole line alone.
                        if(k + 1 < t.size() && t[k + 1] == '=') break;
                        if(k > 0 && std::string("<>!+-*/%&|^=").find(t[k - 1]) != std::string::npos) break;
                        static const std::string opWord = "operator";
                        if(k >= opWord.size() &&
                           t.compare(k - opWord.size(), opWord.size(), opWord) == 0) break;
                        t = t.substr(0, k);
                        while(!t.empty() && (t.back() == ' ' || t.back() == '\t'))
                            t.pop_back();
                        l = std::string(ind, ' ') + t;
                        break;
                    }
                }
            }

            rest.clear();
            for(const auto& l : lines) { rest += l; rest += "\n"; }
        }

        // PYTHON KEYWORDS used as parameter names.
        //
        // Names in an extern declaration are documentation, but cython still
        // parses them, and legal C++ names like `in` (pcl's transform shims)
        // are Python keywords: `transformCloud(const PointCloud[PointXYZ]& in,`
        // was a syntax error. Suffix with `_`, as the libclang emitter does.
        {
            std::vector<std::string> lines;
            {
                std::string line;
                std::istringstream iss(rest);
                while(std::getline(iss, line)) lines.push_back(line);
            }
            for(auto& l : lines)
            {
                std::string body = l;
                size_t ind = 0;
                while(ind < body.size() && (body[ind]==' '||body[ind]=='\t')) ++ind;
                std::string t = body.substr(ind);
                if(t.empty() || t[0]=='#' || t.rfind("from ",0)==0 ||
                   t.rfind("cimport ",0)==0 || t.find("cdef extern from")!=std::string::npos)
                    continue;
                size_t open_ = findParamListOpen(t);
                if(open_ == std::string::npos) continue;
                // a parameter NAME is the identifier just before `,` or `)`
                std::string outp = t;
                for(size_t i = outp.size(); i-- > open_;)
                {
                    if(outp[i] != ',' && outp[i] != ')') continue;
                    size_t e = i;
                    while(e > open_ && (outp[e-1]==' '||outp[e-1]=='\t')) e--;
                    // `const double in[2]`: the name is before the dimensions
                    while(e > open_ && outp[e-1] == ']')
                    {
                        const size_t dim = outp.rfind('[', e - 1);
                        if(dim == std::string::npos || dim <= open_) break;
                        e = dim;
                    }
                    size_t b = e;
                    while(b > open_ &&
                          (std::isalnum((unsigned char)outp[b-1]) || outp[b-1]=='_')) b--;
                    if(b == e) continue;
                    // must be a NAME, i.e. preceded by whitespace after a type
                    if(b == open_ || !(outp[b-1]==' '||outp[b-1]=='\t')) continue;
                    // `int (*async)(int)`: the declared name, not a parameter
                    // (the last pass renames those).
                    if(b > 0 && outp.find('*', open_) == open_ + 1 &&
                       i == outp.find(')', open_)) continue;
                    if(isReservedName(outp.substr(b, e-b))) outp.insert(e, "_");
                }
                if(outp != t) l = std::string(ind, ' ') + outp;
            }
            rest.clear();
            for(const auto& l : lines) { rest += l; rest += "\n"; }
        }

        // --except_plus: append `except +` to every function/method/constructor
        // so a C++ exception becomes a Python one instead of terminating the
        // process. The counterpart of the Python implementation's
        // `except_plus` emitter option, with the two rules the cython compiler
        // establishes:
        //
        //   * ORDER. `const` is only legal AFTER `nogil`, and `except +` only
        //     before it, so the one accepted spelling of a const method is
        //     `... except + nogil const`. `const except +`, `except + const`
        //     and `const nogil` are all syntax errors. With --no_nogil there is
        //     no separator available, so `except +` wins and `const` is dropped
        //     (matching the Python emitter).
        //   * MUTABLE-REFERENCE RETURNS ARE EXEMPT. Cython's try/catch wrapping
        //     stores the result in a by-value temporary, so `except +` on a
        //     `T&` accessor (operator[], at, front, back) would silently hand
        //     out a reference to a copy. Cython's own libcpp declarations do
        //     the same.
        //
        // Runs before the typemap pass; `except +` carries no type name, so the
        // two are order-independent, but keeping it first leaves the typemap
        // operating on the final signature text.
        if(emitExceptPlus)
        {
            std::vector<std::string> lines;
            {
                std::string line;
                std::istringstream iss(rest);
                while(std::getline(iss, line)) lines.push_back(line);
            }
            for(auto& l : lines)
            {
                std::string t = l;
                size_t ind = 0;
                while(ind < t.size() && (t[ind] == ' ' || t[ind] == '\t')) ++ind;
                t = t.substr(ind);
                while(!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r'))
                    t.pop_back();
                if(t.empty() || t[0] == '#') continue;
                // Block headers and non-callable declarations never take it.
                if(t.back() == ':') continue;
                if(t.rfind("ctypedef", 0) == 0 || t.rfind("cdef ", 0) == 0 ||
                   t.rfind("from ", 0) == 0 || t.rfind("cimport ", 0) == 0)
                    continue;
                size_t paramOpen = findParamListOpen(t);
                if(paramOpen == std::string::npos) continue;
                if(t.find(')', paramOpen) == std::string::npos) continue;
                // `int(* fp)(int, int)` is a function-pointer FIELD, not a
                // callable: `except +` there stops stating the member's type
                // and disagrees with both the libclang emitter and this
                // tool's own handling of `ctypedef void(*H)(int)`.
                if(paramOpen + 1 < t.size() && t[paramOpen + 1] == '*') continue;
                if(t.find("except +") != std::string::npos) continue;
                if(returnsMutableReference(t, paramOpen)) continue;

                // Split off the trailing modifiers our emitters appended.
                std::string decl = t;
                bool hadNogil = false, hadConst = false;
                const std::string nogilConst = " nogil const";
                const std::string nogilOnly = " nogil";
                const std::string constOnly = " const";
                if(decl.size() > nogilConst.size() &&
                   decl.compare(decl.size() - nogilConst.size(), nogilConst.size(), nogilConst) == 0)
                {
                    decl.erase(decl.size() - nogilConst.size());
                    hadNogil = hadConst = true;
                }
                else if(decl.size() > nogilOnly.size() &&
                        decl.compare(decl.size() - nogilOnly.size(), nogilOnly.size(), nogilOnly) == 0)
                {
                    decl.erase(decl.size() - nogilOnly.size());
                    hadNogil = true;
                }
                else if(decl.size() > constOnly.size() &&
                        decl.compare(decl.size() - constOnly.size(), constOnly.size(), constOnly) == 0)
                {
                    decl.erase(decl.size() - constOnly.size());
                    hadConst = true;
                }
                // A `const` with no `nogil` to separate it has to go: there is
                // no legal ordering of `const` and `except +` on their own.
                decl += " except +";
                if(hadNogil) decl += " nogil";
                if(hadNogil && hadConst) decl += " const";
                l = std::string(ind, ' ') + decl;
            }
            rest.clear();
            for(const auto& l : lines) { rest += l; rest += "\n"; }
        }

        // --typemap FROM=TO substitutions: word-boundary textual replacement
        // over the final body, the C++ counterpart of the Python typemap's
        // substitutions (pcl_headers.toml). Runs BEFORE the symbol-driven
        // import passes so a target like `uint32_t` gains its stdint import
        // automatically; a target needing a different module (e.g.
        // `vector[int]`) is paired with --extra_cimport by the caller.
        for(const auto& sub : typemapSubstitutions)
        {
            size_t eq = sub.find('=');
            if(eq == std::string::npos || eq == 0)
            {
                // never silent: a typo'd flag should be attributable.
                std::cerr << "warning: ignoring malformed --typemap '" << sub
                          << "' (expected FROM=TO)\n";
                continue;
            }
            // Trim around FROM/TO: a caller (or a config line) writing
            // `A = B` instead of `A=B` otherwise got a FROM with a trailing
            // space, which can never match a word-boundary token — the
            // substitution silently did nothing.
            auto trim = [](std::string v) {
                size_t b = v.find_first_not_of(" \t");
                if(b == std::string::npos) return std::string();
                size_t e = v.find_last_not_of(" \t");
                return v.substr(b, e - b + 1);
            };
            const std::string from = trim(sub.substr(0, eq));
            const std::string to = trim(sub.substr(eq + 1));
            if(from.empty())
            {
                std::cerr << "warning: ignoring --typemap '" << sub
                          << "' (empty FROM)\n";
                continue;
            }
            std::string outBuf;
            outBuf.reserve(rest.size());
            size_t pos = 0;
            while(pos < rest.size())
            {
                size_t hit = rest.find(from, pos);
                if(hit == std::string::npos) { outBuf += rest.substr(pos); break; }
                bool leftOk = hit == 0 ||
                    (!std::isalnum((unsigned char)rest[hit - 1]) && rest[hit - 1] != '_');
                size_t after = hit + from.size();
                bool rightOk = after >= rest.size() ||
                    (!std::isalnum((unsigned char)rest[after]) && rest[after] != '_');
                outBuf += rest.substr(pos, hit - pos);
                outBuf += (leftOk && rightOk) ? to : from;
                pos = after;
            }
            rest = outBuf;
        }

        // Symbol-driven stdint imports: the include-directive mapping misses
        // the C++ spellings (<cstdint>) and transitive includes, so scan the
        // final body for stdint type tokens and import each one actually
        // used. (De-duplicated against imports already collected.)
        {
            static const char* stdintSyms[] = {
                "int8_t", "int16_t", "int32_t", "int64_t",
                "uint8_t", "uint16_t", "uint32_t", "uint64_t",
                "int_least8_t", "int_least16_t", "int_least32_t", "int_least64_t",
                "uint_least8_t", "uint_least16_t", "uint_least32_t", "uint_least64_t",
                "int_fast8_t", "int_fast16_t", "int_fast32_t", "int_fast64_t",
                "uint_fast8_t", "uint_fast16_t", "uint_fast32_t", "uint_fast64_t",
                "intptr_t", "uintptr_t", "intmax_t", "uintmax_t"};
            for(const char* sym : stdintSyms)
            {
                const std::string symStr = sym;
                bool used = false;
                size_t pos = 0;
                while(!used && (pos = rest.find(symStr, pos)) != std::string::npos)
                {
                    bool leftOk = pos == 0 ||
                        (!std::isalnum((unsigned char)rest[pos - 1]) && rest[pos - 1] != '_');
                    size_t after = pos + symStr.size();
                    bool rightOk = after >= rest.size() ||
                        (!std::isalnum((unsigned char)rest[after]) && rest[after] != '_');
                    if(leftOk && rightOk) used = true;
                    pos += symStr.size();
                }
                if(used && !declaresType(rest, symStr) &&
                   std::find(importedSymbols.begin(), importedSymbols.end(), symStr)
                       == importedSymbols.end())
                {
                    importedSymbols.push_back(symStr);
                    importLines.push_back("from libc.stdint cimport " + symStr);
                }
            }
        }

        // C++ `bool` needs `from libcpp cimport bool` — without it Cython
        // silently resolves `bool` to the Python type, which breaks the C++
        // compile of any code calling the method. Detect a word-boundary
        // `bool` in the body and add the import once.
        {
            bool usesBool = false;
            size_t pos = 0;
            while(!usesBool && (pos = rest.find("bool", pos)) != std::string::npos)
            {
                bool leftOk = pos == 0 ||
                    (!std::isalnum((unsigned char)rest[pos - 1]) && rest[pos - 1] != '_');
                size_t after = pos + 4;
                bool rightOk = after >= rest.size() ||
                    (!std::isalnum((unsigned char)rest[after]) && rest[after] != '_');
                if(leftOk && rightOk) usesBool = true;
                pos += 4;
            }
            if(usesBool &&
               std::find(importedSymbols.begin(), importedSymbols.end(), "bool")
                   == importedSymbols.end())
            {
                importedSymbols.push_back("bool");
                importLines.push_back("from libcpp cimport bool");
            }
        }

        // Symbol-driven libcpp.memory imports (same shape as the stdint pass):
        // the include mapping imported all three smart-pointer names whenever
        // `<memory>` was seen — leaving unused `unique_ptr`/`weak_ptr` noise —
        // and none at all when `shared_ptr` only arrives transitively (e.g.
        // referenced by a member typedef in a header that never includes
        // `<memory>` directly). Re-derive from actual use in the final body:
        // add the missing, drop the unused.
        {
            static const char* memSyms[] = { "unique_ptr", "shared_ptr", "weak_ptr" };
            for(const char* sym : memSyms)
            {
                const std::string symStr = sym;
                bool used = false;
                size_t pos = 0;
                while(!used && (pos = rest.find(symStr, pos)) != std::string::npos)
                {
                    bool leftOk = pos == 0 ||
                        (!std::isalnum((unsigned char)rest[pos - 1]) && rest[pos - 1] != '_');
                    size_t after = pos + symStr.size();
                    bool rightOk = after >= rest.size() ||
                        (!std::isalnum((unsigned char)rest[after]) && rest[after] != '_');
                    if(leftOk && rightOk) used = true;
                    pos += symStr.size();
                }

                auto symIt = std::find(importedSymbols.begin(), importedSymbols.end(), symStr);
                if(used && symIt == importedSymbols.end())
                {
                    importedSymbols.push_back(symStr);
                    importLines.push_back("from libcpp.memory cimport " + symStr);
                }
                else if(!used && symIt != importedSymbols.end())
                {
                    importedSymbols.erase(symIt);
                    importLines.erase(
                        std::remove(importLines.begin(), importLines.end(),
                                    "from libcpp.memory cimport " + symStr),
                        importLines.end());
                }
            }
        }

        // <sys/types.h> names (`ssize_t` is built into Cython).
        for(const char* sym : {"blkcnt_t", "blksize_t", "clockid_t", "dev_t", "gid_t",
                               "id_t", "ino_t", "mode_t", "nlink_t", "off_t", "pid_t",
                               "sigset_t", "suseconds_t", "timer_t", "uid_t"})
        {
            const std::string name = sym;
            if(std::find(importedNames.begin(), importedNames.end(), name) != importedNames.end() ||
               !usesType(rest, name) || rest.find(" " + name + "\n") != std::string::npos)
                continue;
            importLines.push_back("from posix.types cimport " + name);
            importedNames.push_back(name);
        }

        // `std::function<void(int)>`; <functional> exports nothing by its own
        // name, so the include mapping never imports it.
        if(usesTemplate(rest, "function") &&
           std::find(importedNames.begin(), importedNames.end(), "function") == importedNames.end() &&
           rest.find("cppclass function[") == std::string::npos)
        {
            importLines.push_back("from libcpp.functional cimport function");
            importedNames.push_back("function");
        }

        // The other names of Cython's own modules, by use like the above: a
        // header has them through another header as often as directly (#75).
        // The same table as typemap.py's _STD_TEMPLATES and _STD_SIMPLE.
        {
            for(const auto& n : stdNames())
            {
                const std::string name = n.name;
                if(std::find(importedNames.begin(), importedNames.end(), name) != importedNames.end() ||
                   !(n.isTemplate ? usesTemplate(rest, name) : usesType(rest, name)) ||
                   declaresType(rest, name))
                    continue;
                importLines.push_back("from " + std::string(n.module) + " cimport " + name);
                importedNames.push_back(name);
            }
        }

        declareReservedNamesAndBases(rest, importedNames);
        resolveForwardDeclarations(rest);
        skipUndeclaredTypes(rest, importLines);

        std::string out;
        for(const auto& imp : importLines)
        {
            out += imp;
            out += "\n";
        }
        if(!importLines.empty())
            out += "\n";
        out += rest;

        std::cout << out;
        fout_pxd << out;
    }

private:
    struct StdName { const char* name; const char* module; bool isTemplate; };
    static const std::vector<StdName>& stdNames()
    {
        static const std::vector<StdName> names = {
            {"vector", "libcpp.vector", true}, {"deque", "libcpp.deque", true},
            {"list", "libcpp.list", true}, {"set", "libcpp.set", true},
            {"multiset", "libcpp.set", true}, {"map", "libcpp.map", true},
            {"multimap", "libcpp.map", true}, {"pair", "libcpp.pair", true},
            {"unordered_map", "libcpp.unordered_map", true},
            {"unordered_set", "libcpp.unordered_set", true},
            {"optional", "libcpp.optional", true}, {"atomic", "libcpp.atomic", true},
            {"complex", "libcpp.complex", true}, {"queue", "libcpp.queue", true},
            {"forward_list", "libcpp.forward_list", true},
            {"priority_queue", "libcpp.queue", true}, {"stack", "libcpp.stack", true},
            {"span", "libcpp.span", true}, {"string", "libcpp.string", false},
            {"string_view", "libcpp.string_view", false}, {"any", "libcpp.any", false},
            {"wchar_t", "libc.stddef", false}, {"time_t", "libc.time", false},
            {"clock_t", "libc.time", false}, {"FILE", "libc.stdio", false}};
        return names;
    }

    // The module a foreign type's `std::` name is cimported from.
    static std::string moduleOf(const std::string& name)
    {
        for(const auto& n : stdNames()) if(name == n.name) return n.module;
        if(name == "bool") return "libcpp";
        if(name.size() > 4 && name.compare(name.size() - 4, 4, "_ptr") == 0) return "libcpp.memory";
        return "libc.stdint";
    }

    // What the header's typedef `name` stands for, "" when that is unknown.
    // A bare name may be a declaration's own namespace short of the full one.
    std::string foreignType(const std::string& name) const
    {
        if(!foreignTypesRead)
        {
            foreignTypesRead = true;
            if(foreignTypesSource) foreignTypes = foreignTypesSource();
        }
        const auto exact = foreignTypes.find(name);
        if(exact != foreignTypes.end()) return exact->second;
        std::string found;
        if(name.find("::") == std::string::npos) return found;
        const std::string tail = "::" + name;
        for(const auto& t : foreignTypes)
        {
            if(t.first.size() <= tail.size() ||
               t.first.compare(t.first.size() - tail.size(), tail.size(), tail) != 0)
                continue;
            if(!found.empty() && found != t.second) return "";
            found = t.second;
        }
        return found;
    }
    mutable bool foreignTypesRead = false;
    mutable std::map<std::string, std::string> foreignTypes;

    // Writes `type` over line[b, e). `const voidp` is `void* const`, whose
    // const a pxd drops.
    static void replaceType(std::string& line, size_t b, size_t e, const std::string& type)
    {
        size_t p = b; while(p > 0 && line[p-1] == ' ') --p;
        const bool isConst = p >= 5 && line.compare(p - 5, 5, "const") == 0 &&
                             (p == 5 || !isNameChar(line[p-6]));
        if(isConst && (type.back() == '*' || type.rfind("const ", 0) == 0)) b = p - 5;
        line.replace(b, e - b, type);
    }

    // Names a pxd cannot use as they are: Python's keywords and the words
    // Cython's own scanner reserves.
    static bool isReservedName(const std::string& name)
    {
        static const char* reserved[] = {
            "False","None","True","and","as","assert","async","await",
            "break","class","continue","def","del","elif","else","except",
            "finally","for","from","global","if","import","in","is",
            "lambda","nonlocal","not","or","pass","raise","return","try",
            "while","with","yield",
            "include","ctypedef","cdef","cpdef","cimport",
            "DEF","IF","ELIF","ELSE"};
        for(const char* r : reserved)
            if(name == r) return true;
        return false;
    }

    // Words Cython reads as something else where a type is expected.
    static bool isReservedTypeName(const std::string& name)
    {
        for(const char* r : {"object", "api", "readonly", "packed", "nogil", "fused", "cppclass"})
            if(name == r) return true;
        return isReservedName(name);
    }

    static bool isNameChar(char c)
    {
        return std::isalnum((unsigned char)c) || c == '_';
    }

    // Where `name` stands as a type in a declaration, from `from` on: it is
    // followed by a declarator, or is a parameter or template argument that
    // has no name. A member or parameter called the same is neither.
    static size_t findTypeUse(const std::string& s, const std::string& name, size_t from = 0)
    {
        for(size_t k = s.find(name, from); k != std::string::npos; k = s.find(name, k + 1))
        {
            size_t e = k + name.size();
            if((k > 0 && (isNameChar(s[k-1]) || s[k-1] == '.')) ||
               (e < s.size() && isNameChar(s[e])))
                continue;
            while(e < s.size() && s[e] == ' ') ++e;
            if(e >= s.size()) continue;
            if(isNameChar(s[e]) || s[e] == '*' || s[e] == '&' || s[e] == '.') return k;
            size_t b = k; while(b > 0 && s[b-1] == ' ') --b;
            if(b >= 5 && s.compare(b - 5, 5, "const") == 0)
            { b -= 5; while(b > 0 && s[b-1] == ' ') --b; }
            if((s[e] == ',' || s[e] == ')' || s[e] == ']' || s[e] == '[') &&
               (b == 0 || s[b-1] == '(' || s[b-1] == ',' || s[b-1] == '['))
                return k;
        }
        return std::string::npos;
    }

    static bool usesType(const std::string& text, const std::string& name)
    {
        std::string line;
        std::istringstream iss(text);
        while(std::getline(iss, line))
        {
            const size_t f = line.find_first_not_of(' ');
            if(f != std::string::npos && line[f] != '#' &&
               findTypeUse(line, name) != std::string::npos)
                return true;
        }
        return false;
    }

    // Whether the text itself declares the type `name` at namespace level.
    static bool declaresType(const std::string& text, const std::string& name)
    {
        std::string line;
        std::istringstream iss(text);
        while(std::getline(iss, line))
        {
            if(line.rfind("    c", 0) != 0) continue;
            for(const char* k : {"cdef cppclass ", "cdef struct ", "cdef union ", "cdef enum "})
            {
                const std::string head = "    " + std::string(k) + name;
                if(line.compare(0, head.size(), head) == 0 &&
                   (line.size() == head.size() || !isNameChar(line[head.size()])))
                    return true;
            }
            if(line.rfind("    ctypedef ", 0) == 0 && ctypedefName(line) == name) return true;
        }
        return false;
    }

    // The name a `ctypedef` line binds: `(*name)(...)`, `name` or `name[3]`.
    static std::string ctypedefName(const std::string& l)
    {
        size_t b = l.find("(*"), e;
        if(b != std::string::npos)
        {
            b += 2; while(b < l.size() && (l[b] == ' ' || l[b] == '*')) ++b;
            e = b; while(e < l.size() && isNameChar(l[e])) ++e;
            return l.substr(b, e - b);
        }
        const size_t open_ = findParamListOpen(l);          // `ctypedef int fn(int)`
        e = open_ == std::string::npos ? l.size() : open_;
        if(e > 0 && l[e-1] == '"')                          // `pass_ "pass"`
        { e = l.rfind('"', e - 2); if(e == std::string::npos) return ""; }
        while(e > 0 && (l[e-1] == ' ' || l[e-1] == ']'))
        {
            if(l[e-1] == ' ') { --e; continue; }
            e = l.rfind('[', e - 1); if(e == std::string::npos) return "";
        }
        b = e; while(b > 0 && isNameChar(l[b-1])) --b;
        return l.substr(b, e - b);
    }

    static bool isStaticMember(const cppast::cpp_entity& e)
    {
        for(auto p = e.parent(); p; p = p.value().parent())
        {
            if(p.value().kind() == cppast::cpp_entity_kind::class_t) return true;
            if(p.value().kind() != cppast::cpp_entity_kind::function_template_t) return false;
        }
        return false;
    }

    // `name[` as a whole word, outside comments' reach: a template in use.
    static bool usesTemplate(const std::string& s, const std::string& name)
    {
        for(size_t k = s.find(name + "["); k != std::string::npos; k = s.find(name + "[", k + 1))
            if(k == 0 || !isNameChar(s[k-1])) return true;
        return false;
    }

    // The position of the quote that closes the literal opened at `i`.
    static size_t endOfLiteral(const std::string& s, size_t i)
    {
        const char quote = s[i];
        for(++i; i < s.size() && s[i] != quote; ++i)
            if(s[i] == '\\') ++i;
        return i < s.size() ? i : s.size() - 1;
    }

    static bool isUnnamed(const std::string& name)
    {
        return name.empty() || name.find("(unnamed") != std::string::npos ||
               name.find("(anonymous") != std::string::npos;
    }

    static bool hasDefaultArgument(const cppast::cpp_template_parameter& p)
    {
        if(p.kind() == cppast::cpp_entity_kind::template_type_parameter_t)
            return bool(static_cast<const cppast::cpp_template_type_parameter&>(p).default_type());
        if(p.kind() == cppast::cpp_entity_kind::non_type_template_parameter_t)
            return bool(static_cast<const cppast::cpp_non_type_template_parameter&>(p).default_value());
        return false;
    }

    // Whether the return type or a parameter's type names `name`.
    static bool signatureUses(const cppast::cpp_function_base& f, const std::string& name)
    {
        auto names = [&](const cppast::cpp_type& t) {
            const std::string s = cppast::to_string(t);
            for(size_t k = s.find(name); k != std::string::npos; k = s.find(name, k + 1))
                if((k == 0 || !isNameChar(s[k-1])) &&
                   (k + name.size() >= s.size() || !isNameChar(s[k + name.size()])))
                    return true;
            return false;
        };
        for(const auto& p : f.parameters())
            if(names(p.type())) return true;
        if(f.kind() == cppast::cpp_entity_kind::function_t)
            return names(static_cast<const cppast::cpp_function&>(f).return_type());
        if(f.kind() == cppast::cpp_entity_kind::member_function_t)
            return names(static_cast<const cppast::cpp_member_function&>(f).return_type());
        return false;
    }

    // A type without the pointers, arrays and cv-qualifiers around it.
    static const cppast::cpp_type& innermostType(const cppast::cpp_type& type)
    {
        const cppast::cpp_type* t = &type;
        for(;;)
        {
            if(t->kind() == cppast::cpp_type_kind::cv_qualified_t)
                t = &static_cast<const cppast::cpp_cv_qualified_type&>(*t).type();
            else if(t->kind() == cppast::cpp_type_kind::pointer_t)
                t = &static_cast<const cppast::cpp_pointer_type&>(*t).pointee();
            else if(t->kind() == cppast::cpp_type_kind::array_t)
                t = &static_cast<const cppast::cpp_array_type&>(*t).value_type();
            else
                return *t;
        }
    }

    static bool hasUnnamedType(const cppast::cpp_entity& e)
    {
        if(e.kind() != cppast::cpp_entity_kind::member_variable_t) return false;
        const auto& t = innermostType(static_cast<const cppast::cpp_member_variable&>(e).type());
        return t.kind() == cppast::cpp_type_kind::user_defined_t &&
               isUnnamed(static_cast<const cppast::cpp_user_defined_type&>(t).entity().name());
    }

    // `struct { ... } pos;`: the unnamed type is followed by the member that
    // uses it. (`union { ... };` is not: its members belong to the class.)
    static bool isTypeOfNextMember(const cppast::cpp_entity& e)
    {
        if(!isUnnamed(e.name()) || !e.parent()) return false;
        const cppast::cpp_entity& parent = e.parent().value();
        if(parent.kind() != cppast::cpp_entity_kind::class_t) return false;
        bool isNext = false;
        for(const auto& child : static_cast<const cppast::cpp_class&>(parent))
        {
            if(isNext) return hasUnnamedType(child);
            isNext = &child == &e;
        }
        return false;
    }

    template <class Template>
    static bool hasParameterPack(const cppast::cpp_entity& e)
    {
        for(const auto& p : static_cast<const Template&>(e).parameters())
            if(p.is_variadic()) return true;
        return false;
    }

    static bool returnsFunctionPointer(const cppast::cpp_type& type)
    {
        const auto kind = innermostType(type).kind();
        return kind == cppast::cpp_type_kind::function_t ||
               kind == cppast::cpp_type_kind::member_function_t;
    }

    // #67: what a pxd does not declare, decided on the AST before any text
    // exists. `note` is the line to write in its place; it stays empty where
    // there is nothing to report: a private member, a deleted function.
    bool isLeftOut(const cppast::cpp_entity& e, const cppast::visitor_info& info,
                   std::string& note) const
    {
        using kind = cppast::cpp_entity_kind;
        auto skipped = [&](const std::string& what, const std::string& why) {
            note = "# skipped: " + what + "  (" + why + ")";
            return true;
        };
        if(e.kind() == kind::access_specifier_t) return false;
        if(info.access != cppast::cpp_public)
        {
            if(e.kind() == kind::class_t || e.kind() == kind::class_template_t ||
               e.kind() == kind::enum_t || e.kind() == kind::type_alias_t)
            {
                const std::string path = pathOf(e);
                const size_t cut = path.rfind("::");
                if(cut != std::string::npos)
                    hiddenTypes[path.substr(0, cut)].push_back(e.name());
            }
            return true;
        }
        switch(e.kind())
        {
            case kind::class_template_specialization_t:
            case kind::function_template_specialization_t:
                return skipped("template specialization of " + e.name(),
                               "Cython declares only the primary template");
            case kind::class_template_t:
                return hasParameterPack<cppast::cpp_class_template>(e) &&
                       skipped("variadic template " + e.name(),
                               "parameter packs are not declarable in Cython");
            case kind::function_template_t:
                return hasParameterPack<cppast::cpp_function_template>(e) &&
                       skipped("variadic template " + e.name(),
                               "parameter packs are not declarable in Cython");
            case kind::alias_template_t:
                return skipped("alias template " + e.name(), "not declarable in Cython");
            case kind::variable_template_t:
                return skipped("variable template " + e.name(), "not declarable in Cython");
            case kind::class_t:                 // (an enum's enumerators stay usable)
                return isTypeOfNextMember(e);
            case kind::member_variable_t:
                return hasUnnamedType(e) &&
                       skipped("member " + e.name(), "its type has no name");
            case kind::conversion_op_t:
            {
                const auto& op = static_cast<const cppast::cpp_conversion_op&>(e);
                if(op.body_kind() == cppast::cpp_function_deleted) return true;
                if(cppast::to_string(op.return_type()) != "bool")
                    return skipped("conversion " + e.name(),
                                   "only operator bool is declarable in Cython");
                note = std::string("bool operator bool()") + (emitNogil ? " nogil" : "") +
                       (cppast::is_const(op.cv_qualifier()) ? " const" : "");
                return true;
            }
            case kind::constructor_t:
                return static_cast<const cppast::cpp_function_base&>(e).body_kind()
                       == cppast::cpp_function_deleted;
            case kind::member_function_t:
            {
                const auto& f = static_cast<const cppast::cpp_member_function&>(e);
                if(f.body_kind() == cppast::cpp_function_deleted) return true;
                return returnsFunctionPointer(f.return_type()) &&
                       skipped("function " + e.name(), "it returns a function pointer");
            }
            case kind::function_t:
            {
                const auto& f = static_cast<const cppast::cpp_function&>(e);
                if(f.body_kind() == cppast::cpp_function_deleted) return true;
                return returnsFunctionPointer(f.return_type()) &&
                       skipped("function " + e.name(), "it returns a function pointer");
            }
            default:
                return false;
        }
    }

    // #67: drop what C++ writes after a parameter list and Cython does not
    // know: `= 0`, `noexcept(...)`, `volatile`, `&`. Only `const` stays.
    static std::string dropSignatureTail(const std::string& s)
    {
        size_t i = s.find_last_of('\n');
        i = i == std::string::npos ? 0 : i + 1;
        int nesting = 0;
        for(; i < s.size(); ++i)
        {
            size_t b = i; while(b > 0 && isNameChar(s[b-1])) --b;
            const bool afterOperator = s.compare(b, i - b, "operator") == 0;
            if(afterOperator && s[i] == '(') { i = s.find(')', i); if(i == std::string::npos) return s; }
            else if(afterOperator && std::string("<>-=").find(s[i]) != std::string::npos)
            {
                // operator<, operator<<, operator->, operator>= ...
                while(i + 1 < s.size() && std::string("<>=-").find(s[i+1]) != std::string::npos) ++i;
            }
            else if(s[i] == '<' || s[i] == '[') ++nesting;
            else if(s[i] == '>' || s[i] == ']') { if(nesting) --nesting; }
            else if(s[i] == '(' && nesting == 0) break;
        }
        if(i >= s.size()) return s;
        int depth = 0; char quote = 0;
        for(; i < s.size(); ++i)
        {
            if(quote) { if(s[i] == '\\') ++i; else if(s[i] == quote) quote = 0; }
            else if(s[i] == '"' || s[i] == '\'') quote = s[i];
            else if(s[i] == '(') ++depth;
            else if(s[i] == ')' && --depth == 0) break;
        }
        if(i >= s.size()) return s;
        const std::string tail = s.substr(i + 1);
        bool isConst = false;
        for(size_t k = tail.find("const"); k != std::string::npos; k = tail.find("const", k + 5))
            if((k == 0 || !isNameChar(tail[k-1])) &&
               (k + 5 >= tail.size() || !isNameChar(tail[k+5]) ||
                tail.compare(k + 5, 8, "noexcept") == 0 ||
                tail.compare(k + 5, 8, "volatile") == 0))
                isConst = true;
        return s.substr(0, i + 1) + (isConst ? " const" : "");
    }

    // #69: `class B;` before its definition. Emitted as an empty class it
    // HID the definition from everything declared in between (cython: "Object
    // of type 'B' has no attribute"). What cython wants is a header without a
    // body, `cdef cppclass B`, under the keyword the definition uses; for a
    // template it crashes on that, and an enum has no such form, so there the
    // definition moves up. A forward declaration nothing needs goes away.
    static void resolveForwardDeclarations(std::string& text)
    {
        struct Item { std::string ns, name, kind; bool isTemplate, isEmpty; std::vector<std::string> lines; };
        std::vector<Item> items;                       // one declaration each
        std::string ns;
        {
            std::string line;
            std::istringstream iss(text);
            while(std::getline(iss, line))
            {
                size_t ind = 0; while(ind < line.size() && line[ind] == ' ') ++ind;
                if(line.rfind("cdef extern from", 0) == 0) ns = line;
                const bool continues = !items.empty() && items.back().kind != "" && ind > 4;
                if(continues && ind < line.size())
                {
                    items.back().lines.push_back(line);
                    std::string t = line.substr(ind);
                    while(!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
                    if(t != "pass") items.back().isEmpty = false;
                    continue;
                }
                Item it{ns, "", "", false, true, {line}};
                std::string t = line.substr(ind);
                while(!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
                if(ind == 4 && !t.empty() && t.back() == ':' && t.rfind("cdef ", 0) == 0)
                    for(const char* k : {"enum class ", "enum ", "cppclass ", "struct ", "union "})
                        if(t.compare(5, std::char_traits<char>::length(k), k) == 0)
                        {
                            size_t b = 5 + std::char_traits<char>::length(k), e = b;
                            while(e < t.size() && isNameChar(t[e])) ++e;
                            it.kind = k; it.name = t.substr(b, e - b);
                            it.isTemplate = e < t.size() && t[e] == '[';
                            break;
                        }
                items.push_back(it);
            }
        }
        auto mentions = [](const Item& it, const std::string& name) {
            for(const auto& l : it.lines)
            {
                size_t f = l.find_first_not_of(' ');
                if(f != std::string::npos && l[f] == '#') continue;
                for(size_t k = l.find(name); k != std::string::npos; k = l.find(name, k + 1))
                    if((k == 0 || !isNameChar(l[k-1])) &&
                       (k + name.size() >= l.size() || !isNameChar(l[k + name.size()])))
                        return true;
            }
            return false;
        };
        for(size_t i = 0; i < items.size(); ++i)
        {
            if(items[i].name.empty() || !items[i].isEmpty) continue;
            size_t def = i;
            for(size_t j = i + 1; j < items.size(); ++j)
                if(items[j].name == items[i].name && items[j].ns == items[i].ns)
                {
                    def = j;
                    if(!items[j].isEmpty) break;
                }
            if(def == i) continue;                                         // opaque
            // a repeated forward declaration says nothing new
            for(size_t j = def - 1; j > i; --j)
                if(items[j].name == items[i].name && items[j].ns == items[i].ns)
                { items.erase(items.begin() + j); --def; }
            bool used = false;
            for(size_t j = i + 1; j < def; ++j) used = used || mentions(items[j], items[i].name);
            if(!used) { items.erase(items.begin() + i); --i; continue; }
            if(!items[def].isTemplate && items[def].kind.rfind("enum", 0) != 0)
            {
                items[i].lines = {"    cdef " + items[def].kind + items[def].name};
                continue;
            }
            bool movable = true;
            for(size_t j = i + 1; j < def; ++j)
                movable = movable && (items[j].name.empty() || !mentions(items[def], items[j].name));
            for(size_t j = i + 1; j < def && movable; ++j)
            {
                const std::string& l = items[j].lines[0];
                size_t f = l.find("ctypedef ");
                if(f != 4) continue;
                size_t e = l.find("(*"), b;
                if(e != std::string::npos) { b = e + 2; while(b < l.size() && l[b] == ' ') ++b; e = b; while(e < l.size() && isNameChar(l[e])) ++e; }
                else { e = l.find('[', l.rfind(' ')); if(e == std::string::npos) e = l.size(); b = e; while(b > 0 && isNameChar(l[b-1])) --b; }
                movable = !mentions(items[def], l.substr(b, e - b));
            }
            if(movable)
            {
                items[i] = items[def];
                items.erase(items.begin() + def);
                continue;
            }
            // It needs a type declared in between: leave out what uses it.
            for(size_t j = i + 1; j < def; ++j)
            {
                bool hasBody = items[j].lines.size() == 1;
                std::vector<std::string> kept;
                for(const auto& l : items[j].lines)
                {
                    const size_t f = l.find_first_not_of(' ');
                    const Item one{"", "", "", false, true, {l}};
                    if(f != std::string::npos && l.back() != ':' && mentions(one, items[i].name))
                    {
                        const std::string lead(f, ' ');
                        if(!kept.empty() && kept.back() == lead + "@staticmethod") kept.pop_back();
                        kept.push_back(lead + "# skipped: " + l.substr(f) + "  (" + items[i].name +
                                       " is defined further down, and cannot move up)");
                        continue;
                    }
                    hasBody = hasBody || (!kept.empty() && f != std::string::npos && l[f] != '#');
                    kept.push_back(l);
                }
                if(!hasBody) kept.push_back("        pass");
                items[j].lines = kept;
            }
            items.erase(items.begin() + i);
            --i;
        }
        text.clear();
        for(const auto& it : items)
            for(const auto& l : it.lines) { text += l; text += "\n"; }
    }

    // The C++ path of a declaration: `ns::Outer::Name`.
    static std::string pathOf(const cppast::cpp_entity& e)
    {
        std::string path = e.name();
        for(auto parent = e.parent(); parent; parent = parent.value().parent())
        {
            const cppast::cpp_entity& p = parent.value();
            // The class inside a template proxy repeats the proxy's name.
            bool names = p.kind() == cppast::cpp_entity_kind::namespace_t ||
                         p.kind() == cppast::cpp_entity_kind::class_template_t ||
                         (p.kind() == cppast::cpp_entity_kind::class_t &&
                          !cppast::is_templated(p));
            if(names && !p.name().empty()) path = p.name() + "::" + path;
        }
        return path;
    }

    // #64: remember the public bases of a class definition. The header line
    // is written from code-generator tokens, which stop at the class name.
    void recordBases(const cppast::cpp_entity& e)
    {
        const cppast::cpp_class* cls = nullptr;
        if(e.kind() == cppast::cpp_entity_kind::class_t)
            cls = &static_cast<const cppast::cpp_class&>(e);
        else if(e.kind() == cppast::cpp_entity_kind::class_template_t)
            cls = &static_cast<const cppast::cpp_class_template&>(e).class_();
        if(cls == nullptr) return;
        std::vector<std::string> bases;
        for(const auto& b : cls->bases())
            if(b.access_specifier() == cppast::cpp_public)
                bases.push_back(cppast::to_string(b.type()));
        if(bases.empty()) return;
        classBases[pathOf(e)] = bases;
    }

    // #85 `typename In::Q`, `typename Outer<T>::In::Q`, `typename Vec<T>::Item`.
    // Only what this pxd is seen to declare: a class nested in the one at hand
    // is written without its outer class, whose parameters are Cython's as
    // well, and a type member of another class template as `Vec[T].Item` --
    // one level, Cython's grammar has no more. The rest is left for the skip
    // pass.
    static std::string resolveTypename(const std::string& text)
    {
        struct Scope { std::string path, name, params; size_t ind; };
        std::vector<std::string> lines;
        {
            std::istringstream iss(text);
            for(std::string line; std::getline(iss, line);) lines.push_back(line);
        }
        std::map<std::string, std::set<std::string>> members;   // path -> its types
        // The scopes line i is in; fills the tables on the first pass.
        auto walk = [&](auto&& use) {
            std::vector<Scope> open;
            for(size_t i = 0; i < lines.size(); ++i)
            {
                const std::string& l = lines[i];
                const size_t ind = l.find_first_not_of(' ');
                if(ind == std::string::npos || l[ind] == '#') continue;
                while(!open.empty() && open.back().ind >= ind) open.pop_back();
                use(i, open);
                size_t b = ind;
                if(l.compare(b, 5, "cdef ") == 0) b += 5;
                const bool alias = l.compare(b, 9, "ctypedef ") == 0;
                bool isClass = false, isType = false;
                if(!alias)
                    for(const std::string kw : {"cppclass ", "struct ", "union ",
                                                "enum class ", "enum "})
                        if(l.compare(b, kw.size(), kw) == 0)
                        {
                            b += kw.size();
                            isType = true;
                            isClass = kw[0] != 'e';
                            break;
                        }
                if(alias && l.back() != ':' && l.find('(') == std::string::npos)
                {
                    size_t e = l.size(); b = e;          // binds its last word
                    while(b > 0 && isNameChar(l[b-1])) --b;
                    isType = e > b;
                }
                if(!isType) continue;
                size_t e = b; while(e < l.size() && isNameChar(l[e])) ++e;
                const std::string name = l.substr(b, e - b);
                if(name.empty()) continue;
                const std::string outer = open.empty() ? "" : open.back().path;
                members[outer].insert(name);
                if(!isClass || l.back() != ':') continue;
                std::string params;
                if(e < l.size() && l[e] == '[')
                    for(char c : l.substr(e + 1, l.find(']', e) - e - 1))
                        if(c != ' ' && c != '=' && c != '*') params += c;
                const std::string path = outer.empty() ? name : outer + "." + name;
                members[path];
                open.push_back({path, name, params, ind});
            }
        };
        walk([](size_t, const std::vector<Scope>&) {});
        auto has = [&](const std::string& path, const std::string& name) {
            const auto it = members.find(path);
            return it != members.end() && it->second.count(name) > 0;
        };
        auto resolve = [&](const std::string& head, const std::string& args,
                           std::vector<std::string> rest,
                           const std::vector<Scope>& open) -> std::string {
            std::string plain;
            for(char c : args) if(c != ' ') plain += c;
            for(size_t k = open.size(); k-- > 0;)
            {
                std::string path = open[k].path;
                if(head == open[k].name && (args.empty() || plain == open[k].params))
                    ;                                       // Outer[T]::In.Q
                else if(args.empty() && has(path, head))
                    rest.insert(rest.begin(), head);        // In.Q
                else
                    continue;
                // the bare name must not mean another type further in
                for(size_t j = k + 1; j < open.size(); ++j)
                    if(has(open[j].path, rest[0])) return "";
                std::string out;
                for(const auto& part : rest)
                {
                    if(!has(path, part)) return "";
                    path += "." + part;
                    out += (out.empty() ? "" : ".") + part;
                }
                return out;
            }
            if(!args.empty() && rest.size() == 1 && has(head, rest[0]))
                return head + "[" + args + "]." + rest[0];
            return "";
        };
        // Every pass writes its lines in place, so the tables stay right.
        walk([&](size_t i, const std::vector<Scope>& open) {
            static const std::string kw = "typename ";
            std::string l = lines[i];
            // the last one first: `typename Vec[typename In.Q]::Item`
            for(size_t at = l.rfind(kw); at != std::string::npos;
                at = at == 0 ? std::string::npos : l.rfind(kw, at - 1))
            {
                if(at > 0 && isNameChar(l[at-1])) continue;
                size_t b = at + kw.size(), e = b;
                while(e < l.size() && isNameChar(l[e])) ++e;
                const std::string head = l.substr(b, e - b);
                std::string args;
                if(e < l.size() && l[e] == '[')
                {
                    int depth = 0; size_t c = e;
                    for(; c < l.size(); ++c)
                        if(l[c] == '[') ++depth;
                        else if(l[c] == ']' && --depth == 0) break;
                    if(c >= l.size()) continue;
                    args = l.substr(e + 1, c - e - 1);
                    e = c + 1;
                }
                std::vector<std::string> parts;
                while(e < l.size())
                {
                    const size_t sep = l[e] == '.' ? 1 : l.compare(e, 2, "::") == 0 ? 2 : 0;
                    if(sep == 0) break;
                    b = e + sep; e = b;
                    while(e < l.size() && isNameChar(l[e])) ++e;
                    parts.push_back(l.substr(b, e - b));
                }
                if(parts.empty() || (e < l.size() && l[e] == '[')) continue;
                const std::string name = resolve(head, args, parts, open);
                if(!name.empty()) l.replace(at, e - at, name);
            }
            lines[i] = l;
        });
        std::string out;
        for(const auto& l : lines) out += l + "\n";
        return out;
    }

    // C++ base spelling -> Cython: `a::V<int>` -> `V[int]`.
    static std::string baseToCython(const std::string& cpp)
    {
        std::string out;
        for(size_t i = 0; i < cpp.size(); ++i)
        {
            if(cpp.compare(i, 2, "::") == 0)
            {
                while(!out.empty() && isNameChar(out.back())) out.pop_back();
                ++i;
            }
            else if(cpp[i] == '<') out += '[';
            else if(cpp[i] == '>')
            {
                while(!out.empty() && out.back() == ' ') out.pop_back();
                out += ']';
            }
            else out += cpp[i];
        }
        return out;
    }

    // The last pass, because it writes text the earlier ones would misread
    // (a quoted C++ name with `::` in it, parentheses in a block header).
    //
    // #63 A name Cython reserves is legal C++ (`int pass;`, `void import();`).
    //     It is declared under another name TOGETHER with the C++ one,
    //     `int pass_ "pass"`; the suffix alone satisfies cython and then names
    //     a member that does not exist. Cython qualifies a class member through
    //     its object, but writes any other quoted name verbatim, so functions,
    //     variables and unscoped enumerators spell their scope out. A type, an
    //     `enum class` enumerator (cython ignores its quoted name) and an
    //     enumerator inside a template cannot be renamed, and are skipped.
    // #64 Public bases go into the class header, and a base that is a `cdef
    //     struct` becomes a cppclass: cython crashes on a struct base.
    // #82 What a class's redefined typedefs mean to others: its derived
    // classes and `Class::X` anywhere. The pxd's X is the base class's.
    struct Redefined
    {
        std::vector<std::string> params;             // of a class template
        std::vector<std::string> members;            // its own type names
        std::map<std::string, std::string> types;    // "" cannot be written
    };

    static std::string replaceWords(const std::string& s,
                                    const std::map<std::string, std::string>& to)
    {
        std::string res;
        for(size_t i = 0; i < s.size();)
        {
            if(!isNameChar(s[i])) { res += s[i++]; continue; }
            size_t e = i; while(e < s.size() && isNameChar(s[e])) ++e;
            const std::string word = s.substr(i, e - i);
            auto it = to.find(word);
            res += it == to.end() || (i > 0 && s[i-1] == '.') ? word : it->second;
            i = e;
        }
        return res;
    }

    // `T, U` of `[T, U]...`; `end` is set behind the bracket.
    static std::vector<std::string> bracketList(const std::string& s, size_t open_, size_t& end)
    {
        std::vector<std::string> res;
        end = open_;
        if(open_ >= s.size() || s[open_] != '[') return res;
        int depth = 0;
        std::string cur;
        for(size_t i = open_; i < s.size(); ++i)
        {
            const char c = s[i];
            if((c == '[' || c == '(') && depth++ == 0) continue;
            if((c == ']' || c == ')') && --depth == 0) { end = i + 1; break; }
            if(c == ',' && depth == 1) { res.push_back(cur); cur.clear(); continue; }
            if(c != ' ' || !cur.empty()) cur += c;
        }
        res.push_back(cur);
        return res;
    }

    // The type `name` of class `r` written out for `cls` with `args`; "" if
    // it cannot be. Inside a derived class nested names need no qualifier.
    static std::string redefinedType(const Redefined& r, const std::string& name,
                                     const std::string& cls,
                                     const std::vector<std::string>& args, bool derived)
    {
        std::map<std::string, std::string> to;
        if(!derived)
            for(const auto& m : r.members) to[m] = cls + "." + m;
        for(size_t i = 0; i < r.params.size(); ++i)
            to[r.params[i]] = i < args.size() ? args[i] : "";
        const std::string& type = r.types.at(name);
        for(size_t i = args.size(); i < r.params.size(); ++i)
            if(usesWord(type, r.params[i])) return "";
        return replaceWords(type, to);
    }

    static bool usesWord(const std::string& s, const std::string& word)
    {
        return replaceWords(s, {{word, ""}}) != s;
    }

    void declareReservedNamesAndBases(std::string& text, std::vector<std::string> known)
    {
        std::vector<std::string> lines;
        {
            std::string line;
            std::istringstream iss(text);
            while(std::getline(iss, line)) lines.push_back(line);
        }
        auto indentOf = [](const std::string& l) {
            size_t n = 0; while(n < l.size() && l[n] == ' ') ++n; return n;
        };

        struct Scope
        {
            size_t indent; std::string kind, name; bool isTemplate;
            std::vector<std::string> hidden;               // see hiddenTypes
            std::vector<std::string> inherited;            // typedefs of its bases
            std::map<std::string, std::string> writtenOut; // see #72
        };
        std::map<std::string, std::vector<std::string>> typedefsOf;   // by class
        std::map<std::string, Redefined> redefinedIn;                 // by class
        std::vector<Scope> scopes;
        std::string ns;
        std::vector<std::string> out;
        std::map<std::string, size_t> headerOf;           // record -> line in out
        std::map<std::string, std::string> aliasOf;       // ctypedef -> its type
        std::vector<std::string> droppedTypes;
        std::vector<std::string> fileHidden;              // skipped typedefs
        size_t dropDeeperThan = std::string::npos;

        for(std::string l : lines)
        {
            size_t ind = indentOf(l);
            std::string t = l.substr(ind);
            while(!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r'))
                t.pop_back();
            if(t.empty()) { out.push_back(l); continue; }
            if(dropDeeperThan != std::string::npos)
            {
                if(ind > dropDeeperThan) continue;
                dropDeeperThan = std::string::npos;
            }
            while(!scopes.empty() && ind <= scopes.back().indent) scopes.pop_back();
            const std::string lead(ind, ' ');
            auto skip = [&](const std::string& what, const std::string& why) {
                // A @staticmethod line belongs to the declaration below it.
                if(!out.empty() && out.back() == lead + "@staticmethod") out.pop_back();
                out.push_back(lead + "# skipped: " + what + "  (" + why + ")");
            };

            if(ind == 0)
            {
                size_t k = t.find(" namespace \"");
                ns.clear();
                if(k != std::string::npos)
                    ns = t.substr(k + 12, t.find('"', k + 12) - k - 12);
                out.push_back(l);
                continue;
            }
            if(t.rfind("# skipped: ctypedef ", 0) == 0)
            {
                // What names the typedef cannot be declared either.
                size_t e = t.rfind("  ("), b = t.find("(*");
                if(b != std::string::npos && b < e)
                    e = b = b + 2;
                else
                    b = e;
                while(e < t.size() && isNameChar(t[e])) ++e;
                while(b > 0 && isNameChar(t[b-1])) --b;
                const std::string name = t.substr(b, e - b);
                if(!name.empty() && std::find(known.begin(), known.end(), name) == known.end())
                    (scopes.empty() ? fileHidden : scopes.back().hidden).push_back(name);
            }
            if(t[0] == '#' || t[0] == '@') { out.push_back(l); continue; }

            // ---- block headers
            if(t.back() == ':')
            {
                std::string h = t.rfind("cdef ", 0) == 0 ? t.substr(5) : t;
                Scope sc{ind, "", "", false, {}, {}, {}};
                for(const char* k : {"enum class", "enum", "cppclass", "struct", "union"})
                {
                    std::string kw = k;
                    if(h.rfind(kw, 0) == 0 && h.size() > kw.size() && !isNameChar(h[kw.size()]))
                    { sc.kind = kw; h.erase(0, kw.size()); break; }
                }
                size_t b = 0; while(b < h.size() && h[b] == ' ') ++b;
                size_t e = b; while(e < h.size() && isNameChar(h[e])) ++e;
                sc.name = h.substr(b, e - b);
                sc.isTemplate = e < h.size() && h[e] == '[';
                if(isReservedTypeName(sc.name))
                {
                    skip(t.substr(0, t.size() - 1), "a type name reserved in Cython");
                    droppedTypes.push_back(sc.name);
                    dropDeeperThan = ind;
                    continue;
                }
                std::string line = l;
                std::string path = ns;
                for(const auto& s : scopes) path += (path.empty() ? "" : "::") + s.name;
                path += (path.empty() ? "" : "::") + sc.name;
                if(hiddenTypes.count(path)) sc.hidden = hiddenTypes[path];
                auto found = classBases.find(path);
                if(found != classBases.end() && (sc.kind == "cppclass" || sc.kind == "struct"))
                {
                    std::string list;
                    for(const auto& cppBase : found->second)
                    {
                        std::string base = baseToCython(cppBase);
                        size_t n = 0; while(n < base.size() && isNameChar(base[n])) ++n;
                        std::string head = base.substr(0, n);
                        // `Writer::Factory`, a class nested in one declared here
                        std::string outer;
                        const size_t q = cppBase.substr(0, cppBase.find('<')).rfind("::");
                        if(q != std::string::npos)
                        {
                            size_t from = q; while(from > 0 && isNameChar(cppBase[from-1])) --from;
                            outer = cppBase.substr(from, q - from);
                            if(headerOf.count(outer)) { base = outer + "." + base; n = base.find(head, outer.size()) + head.size(); }
                            else outer.clear();
                        }
                        bool usable = std::find(known.begin(), known.end(), head) != known.end() &&
                                      // `class exception : public std::exception`
                                      (!outer.empty() || head != sc.name);
                        // Cython has no non-type template arguments.
                        for(size_t i = n; i < base.size(); ++i)
                            if(std::isdigit((unsigned char)base[i]) && !isNameChar(base[i-1]))
                                usable = false;
                        if(!usable)
                        {
                            out.push_back(lead + "# skipped: base class " + cppBase + " of " +
                                          sc.name + "  (not declared in this pxd, or it "
                                          "has a non-type template argument)");
                            continue;
                        }
                        list += (list.empty() ? "" : ", ") + base;
                        while(aliasOf.count(head)) head = aliasOf[head];
                        for(const auto& td : typedefsOf[head]) sc.inherited.push_back(td);
                        if(redefinedIn.count(head))
                        {
                            const Redefined& r = redefinedIn[head];
                            size_t end;
                            const auto args = bracketList(base, n, end);
                            for(const auto& ty : r.types)
                            {
                                const std::string w = redefinedType(r, ty.first, base, args, true);
                                if(w.empty()) sc.hidden.push_back(ty.first);
                                else sc.writtenOut[ty.first] = w;
                            }
                        }
                        auto hdr = headerOf.find(head);
                        if(hdr != headerOf.end())
                        {
                            std::string& baseLine = out[hdr->second];
                            size_t at = baseLine.find("struct ");
                            if(at != std::string::npos && at <= indentOf(baseLine) + 5)
                                baseLine.replace(at, 7, "cppclass ");
                        }
                    }
                    if(!list.empty())
                    {
                        size_t at = line.find("struct ");
                        if(sc.kind == "struct" && at != std::string::npos)
                            line.replace(at, 7, "cppclass ");
                        line.erase(line.rfind(':'));
                        line += "(" + list + "):";
                    }
                }
                if(!sc.name.empty())
                {
                    known.push_back(sc.name);
                    headerOf[sc.name] = out.size();
                    typedefsOf[sc.name] = sc.inherited;
                    Redefined r;
                    size_t end;
                    for(std::string param : bracketList(h, e, end))
                        r.params.push_back(param.substr(0, param.find_first_of("= ")));
                    for(const auto& w : sc.writtenOut) r.types[w.first] = w.second;
                    for(const auto& x : sc.hidden)
                        if(std::find(sc.inherited.begin(), sc.inherited.end(), x)
                           != sc.inherited.end())
                            r.types[x] = "";
                    if(!scopes.empty()) redefinedIn[scopes.back().name].members.push_back(sc.name);
                    redefinedIn[sc.name] = r;
                }
                out.push_back(line);
                scopes.push_back(sc);
                continue;
            }

            if(t == "pass") { out.push_back(l); continue; }
            // `\x02` marks an enumerator that is really called `pass`.
            if(t[0] == '\x02') t.erase(0, 1);

            // ---- a use of a type that was just skipped
            {
                std::string hit;
                for(size_t i = 0; i < t.size() && hit.empty();)
                {
                    if(!isNameChar(t[i])) { ++i; continue; }
                    size_t e = i; while(e < t.size() && isNameChar(t[e])) ++e;
                    std::string word = t.substr(i, e - i);
                    size_t after = e; while(after < t.size() && t[after] == ' ') ++after;
                    // a type is followed by a declarator, a member is not
                    if(after < t.size() && (isNameChar(t[after]) || t[after] == '*' ||
                       t[after] == '&' || t[after] == ']' ) &&
                       std::find(droppedTypes.begin(), droppedTypes.end(), word)
                           != droppedTypes.end())
                        hit = word;
                    i = e;
                }
                if(!hit.empty())
                {
                    skip(t, "uses " + hit + ", a type name reserved in Cython");
                    continue;
                }
            }

            // ---- a use of a type this class hides, or had to write out
            {
                std::string hit;
                bool rewritten = false;
                for(const auto& h : fileHidden)
                    if(findTypeUse(t, h) != std::string::npos &&
                       std::find(known.begin(), known.end(), h) == known.end())
                        hit = h;
                for(const auto& s : scopes)
                {
                    auto find = [&](const std::string& name, size_t from) {
                        const size_t q = findTypeUse(t, s.name + "." + name, from);
                        return q != std::string::npos ? q : findTypeUse(t, name, from);
                    };
                    for(const auto& h : s.hidden)
                        if(find(h, 0) != std::string::npos) hit = h;
                    for(const auto& w : s.writtenOut)
                        for(size_t at = find(w.first, 0); at != std::string::npos;
                            at = find(w.first, at + w.second.size()))
                        {
                            const size_t len = w.first.size() +
                                (t.compare(at, s.name.size() + 1, s.name + ".") == 0
                                     ? s.name.size() + 1 : 0);
                            t.replace(at, len, w.second);
                            rewritten = true;
                        }
                }
                // `Derived.X` / `Derived[int].X` of another class (#82)
                for(size_t i = 0; i < t.size() && hit.empty();)
                {
                    if(!isNameChar(t[i]) || (i > 0 && t[i-1] == '.')) { ++i; continue; }
                    size_t e = i; while(e < t.size() && isNameChar(t[e])) ++e;
                    const size_t from = i;
                    const auto found = redefinedIn.find(t.substr(i, e - i));
                    i = e;
                    if(found == redefinedIn.end() || found->second.types.empty()) continue;
                    size_t dot;
                    const auto args = bracketList(t, e, dot);
                    if(dot >= t.size() || t[dot] != '.') continue;
                    size_t end = dot + 1; while(end < t.size() && isNameChar(t[end])) ++end;
                    const std::string name = t.substr(dot + 1, end - dot - 1);
                    if(!found->second.types.count(name)) continue;
                    const std::string w = redefinedType(found->second, name,
                                                        t.substr(from, dot - from), args, false);
                    if(w.empty()) { hit = t.substr(from, end - from); break; }
                    t.replace(from, end - from, w);
                    i = from + w.size();
                    rewritten = true;
                }
                if(!hit.empty())
                {
                    skip(t, "uses " + hit + ", which this pxd does not declare");
                    if(t.rfind("ctypedef ", 0) == 0)
                    {
                        size_t b = t.size();
                        while(b > 0 && isNameChar(t[b-1])) --b;
                        (scopes.empty() ? fileHidden : scopes.back().hidden)
                            .push_back(t.substr(b));
                    }
                    continue;
                }
                if(rewritten) l = lead + t;
            }

            const bool inEnum = !scopes.empty() && scopes.back().kind.rfind("enum", 0) == 0;
            size_t b = std::string::npos, e = std::string::npos;     // the declared name
            size_t open_ = inEnum ? std::string::npos : findParamListOpen(t);
            if(inEnum)
            {
                b = 0; e = 0; while(e < t.size() && isNameChar(t[e])) ++e;
            }
            else if(open_ != std::string::npos && open_ + 1 < t.size() && t[open_ + 1] == '*')
            {
                b = open_ + 2; while(b < t.size() && t[b] == ' ') ++b;
                e = b; while(e < t.size() && isNameChar(t[e])) ++e;
            }
            else
            {
                e = open_ == std::string::npos ? t.size() : open_;
                // step back over `[T]` / `[3][4]`
                for(;;)
                {
                    while(e > 0 && t[e-1] == ' ') --e;
                    if(e == 0 || t[e-1] != ']') break;
                    int depth = 0;
                    while(e > 0)
                    {
                        --e;
                        if(t[e] == ']') ++depth;
                        else if(t[e] == '[' && --depth == 0) break;
                    }
                }
                b = e; while(b > 0 && isNameChar(t[b-1])) --b;
            }
            const std::string name = t.substr(b, e - b);
            if(t.rfind("ctypedef ", 0) == 0)
            {
                if(isReservedTypeName(name))
                {
                    skip(t, "a type name reserved in Cython");
                    droppedTypes.push_back(name);
                    continue;
                }
                if(!scopes.empty())
                {
                    // #72: cython takes this for a second declaration of the
                    // base class's typedef (every PCL class has its own Ptr).
                    Scope& sc = scopes.back();
                    if(std::find(sc.inherited.begin(), sc.inherited.end(), name)
                       != sc.inherited.end())
                    {
                        const bool simple = open_ == std::string::npos && e == t.size();
                        skip(t, std::string("a base class has a typedef of this name; its "
                                "uses are ") + (simple ? "written out" : "skipped"));
                        if(simple)
                        {
                            std::string type = t.substr(9, b - 9);
                            while(!type.empty() && type.back() == ' ') type.pop_back();
                            sc.writtenOut[name] = type;
                            redefinedIn[sc.name].types[name] = type;
                        }
                        else
                        {
                            sc.writtenOut.erase(name);
                            sc.hidden.push_back(name);
                            redefinedIn[sc.name].types[name] = "";
                        }
                        continue;
                    }
                    typedefsOf[sc.name].push_back(name);
                    redefinedIn[sc.name].members.push_back(name);
                }
                known.push_back(name);
                size_t f = 9; while(f < t.size() && isNameChar(t[f])) ++f;
                if(t.substr(9, f - 9) != name) aliasOf[name] = t.substr(9, f - 9);
                out.push_back(l);
                continue;
            }
            if(!isReservedName(name)) { out.push_back(l); continue; }

            std::string scope;
            bool inTemplate = false;
            if(inEnum || scopes.empty())
            {
                scope = ns;
                for(size_t i = 0; i + (inEnum ? 1 : 0) < scopes.size(); ++i)
                {
                    scope += (scope.empty() ? "" : "::") + scopes[i].name;
                    inTemplate = inTemplate || scopes[i].isTemplate;
                }
                if(!scope.empty()) scope += "::";
            }
            if(inEnum && (inTemplate || scopes.back().kind == "enum class"))
            {
                skip(t, "a name reserved in Cython that cannot be renamed here");
                continue;
            }
            out.push_back(lead + t.substr(0, b) + name + "_ \"" + scope + name + "\"" +
                          t.substr(e));
        }

        // #73: `class X;` in a class, defined further down in it: an empty
        // body would hide the definition, a header alone does not.
        for(size_t i = 0; i + 1 < out.size(); ++i)
        {
            const size_t ind = indentOf(out[i]);
            const std::string t = out[i].substr(ind);
            if(ind <= 4 || t.back() != ':' || (t.rfind("cppclass ", 0) != 0 && t.rfind("struct ", 0) != 0) ||
               out[i+1] != std::string(ind + 4, ' ') + "pass")
                continue;
            std::string name = t.substr(t.find(' ') + 1);
            name.erase(std::min(name.find_first_of("(:[ "), name.size()));
            bool used = false;
            for(size_t j = i + 2; j < out.size(); ++j)
            {
                const size_t k = indentOf(out[j]);
                if(k >= out[j].size()) continue;
                if(k < ind) break;
                const std::string h = out[j].substr(k);
                size_t n = k == ind && h.back() == ':' ? h.find(' ') : std::string::npos;
                if(n != std::string::npos && (h.rfind("cppclass ", 0) == 0 || h.rfind("struct ", 0) == 0) &&
                   h.compare(n + 1, name.size(), name) == 0 && !isNameChar(h[n + 1 + name.size()]))
                {
                    out.erase(out.begin() + i, out.begin() + i + 2);
                    if(used)
                        out.insert(out.begin() + i, std::string(ind, ' ') + h.substr(0, n + 1) + name);
                    break;
                }
                used = used || out[j].find(name) != std::string::npos;
            }
        }

        writeBodies(out, text);
    }

    // A body left with nothing but comments still needs a statement.
    static void writeBodies(const std::vector<std::string>& out, std::string& text)
    {
        auto indentOf = [](const std::string& l) {
            size_t n = 0; while(n < l.size() && l[n] == ' ') ++n; return n;
        };
        text.clear();
        for(size_t i = 0; i < out.size(); ++i)
        {
            text += out[i]; text += "\n";
            std::string t = out[i];
            while(!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
            size_t ind = indentOf(t);
            if(t.empty() || t.back() != ':' || t[ind] == '#') continue;
            bool body = false;
            for(size_t j = i + 1; j < out.size() && !body; ++j)
            {
                size_t k = indentOf(out[j]);
                if(k >= out[j].size()) continue;
                if(k <= ind) break;
                body = out[j][k] != '#';
            }
            if(!body) text += std::string(ind + 4, ' ') + "pass\n";
        }
    }

    // #75 The very last pass: a declaration naming a type that nothing in the
    // pxd declares or cimports is left out, with the reason. One such line is
    // enough for cython to reject the whole file, and a real header takes most
    // of its types from other headers. What names a dropped ctypedef goes too,
    // hence the repetition. The Python implementation resolves names the same
    // way (typemap.py, known_names).
    void skipUndeclaredTypes(std::string& text, std::vector<std::string>& importLines) const
    {
        struct Scope
        {
            int parent; std::string name; bool isEnum, isUnion;
            std::vector<std::string> params, bases;
        };
        struct Line { std::string raw, t; size_t ind; int scope; bool checked, skipped; std::string declares; int written = 0; };
        std::vector<Line> lines;
        std::vector<Scope> scopes;
        std::vector<std::string> values;                    // usable as array sizes

        auto namesIn = [](const std::string& s) {
            std::vector<std::string> names;
            for(size_t i = 0; i < s.size();)
            {
                if(!isNameChar(s[i])) { ++i; continue; }
                size_t e = i; while(e < s.size() && isNameChar(s[e])) ++e;
                if(!std::isdigit((unsigned char)s[i])) names.push_back(s.substr(i, e - i));
                i = e;
            }
            return names;
        };
        auto closing = [](const std::string& s, size_t open_) {
            int depth = 0;
            for(size_t i = open_; i < s.size(); ++i)
                if(s[i] == '[') ++depth;
                else if(s[i] == ']' && --depth == 0) return i;
            return std::string::npos;
        };
        auto has = [](const std::vector<std::string>& v, const std::string& n) {
            return std::find(v.begin(), v.end(), n) != v.end();
        };

        // ---- read the declarations and the scopes they stand in
        {
            std::vector<std::pair<size_t, int>> open_;       // indent, scope
            size_t dropDeeperThan = std::string::npos;
            std::string line;
            std::istringstream iss(text);
            while(std::getline(iss, line))
            {
                Line l{line, "", 0, -1, false, false, ""};
                while(l.ind < line.size() && line[l.ind] == ' ') ++l.ind;
                if(l.ind > dropDeeperThan) continue;
                dropDeeperThan = std::string::npos;
                l.t = line.substr(l.ind);
                while(!l.t.empty() && (l.t.back() == ' ' || l.t.back() == '\r')) l.t.pop_back();
                if(l.t.empty() || l.t[0] == '#' || l.t[0] == '@' || l.t == "pass")
                { lines.push_back(l); continue; }
                while(!open_.empty() && l.ind <= open_.back().first) open_.pop_back();
                l.scope = open_.empty() ? -1 : open_.back().second;
                if(l.ind == 0) { open_.clear(); lines.push_back(l); continue; }

                // Cython nests nothing in a union.
                if(l.t.back() == ':' && l.scope >= 0 && scopes[l.scope].isUnion)
                {
                    l.raw = std::string(l.ind, ' ') + "# skipped: " +
                            l.t.substr(0, l.t.size() - 1) + "  (Cython has no types inside a union)";
                    lines.push_back(l);
                    dropDeeperThan = l.ind;
                    continue;
                }

                std::string h = l.t.rfind("cdef ", 0) == 0 ? l.t.substr(5) : l.t;
                const bool isUnion = h.rfind("union ", 0) == 0;
                bool isRecord = false, isEnum = false;
                for(const char* k : {"enum class ", "enum ", "cppclass ", "struct ", "union ",
                                     "enum:", "ctypedef enum "})
                {
                    const std::string kw = k;
                    if(h.compare(0, kw.size(), kw) != 0) continue;
                    // `struct tm* now()` declares no struct
                    size_t e = kw.size(); while(e < h.size() && isNameChar(h[e])) ++e;
                    if(kw != "enum:" && h.back() != ':' && e != h.size()) break;
                    isRecord = true; isEnum = kw.find("enum") != std::string::npos;
                    h.erase(0, kw.size());
                    break;
                }
                if(isRecord)
                {
                    Scope sc{l.scope, "", isEnum, isUnion, {}, {}};
                    size_t e = 0; while(e < h.size() && isNameChar(h[e])) ++e;
                    sc.name = h.substr(0, e);
                    if(e < h.size() && h[e] == '[')
                    {
                        size_t c = closing(h, e);
                        if(c != std::string::npos)
                        { sc.params = namesIn(h.substr(e, c - e)); e = c + 1; }
                    }
                    if(e < h.size() && h[e] == '(')
                    {
                        int depth = 0; size_t b = e + 1;
                        for(size_t i = e; i < h.size(); ++i)
                        {
                            if(h[i] == '(' || h[i] == '[') ++depth;
                            else if(h[i] == ']') --depth;
                            if((h[i] == ',' && depth == 1) || (h[i] == ')' && --depth == 0))
                            {
                                std::string base = h.substr(b, i - b);
                                base = base.substr(0, base.find('['));
                                const auto names = namesIn(base);        // `Outer.Base`
                                if(!names.empty()) sc.bases.push_back(names.back());
                                b = i + 1;
                            }
                        }
                    }
                    l.declares = sc.name;
                    if(l.t.back() == ':')
                    {
                        open_.push_back({l.ind, (int)scopes.size()});
                        scopes.push_back(sc);
                    }
                    lines.push_back(l);
                    continue;
                }
                if(l.scope >= 0 && scopes[l.scope].isEnum)
                {
                    const auto names = namesIn(l.t);
                    if(!names.empty()) values.push_back(names[0]);
                    lines.push_back(l);
                    continue;
                }
                if(l.t.rfind("ctypedef ", 0) == 0) l.declares = ctypedefName(l.t);
                l.checked = true;
                lines.push_back(l);
            }
        }

        // ---- what is declared, and what the cimports bring
        std::vector<std::string> imported, curated;          // curated: contents unknown
        for(const auto& imp : importLines)
        {
            const size_t k = imp.rfind("cimport ");
            if(k == std::string::npos) continue;
            const bool own = std::find(extraCimports.begin(), extraCimports.end(), imp) != extraCimports.end();
            std::istringstream names(imp.substr(k + 8));
            for(std::string n; std::getline(names, n, ',');)
            {
                const auto words = namesIn(n);               // `x as y` binds y
                if(words.empty()) continue;
                imported.push_back(words.back());
                if(own) curated.push_back(words.back());
            }
        }
        static const std::vector<std::string> builtin = {
            "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
            "bint", "size_t", "ssize_t", "ptrdiff_t", "Py_ssize_t", "const", "volatile"};
        static const std::vector<std::string> keywords = {
            "nogil", "except", "operator", "ctypedef", "cdef", "struct", "union", "enum",
            "class", "cppclass"};

        for(bool changed = true; changed;)
        {
            changed = false;
            std::vector<std::string> global;
            std::vector<std::vector<std::string>> members(scopes.size());
            std::map<std::string, std::string> aliasOf;
            for(const auto& l : lines)
            {
                if(l.declares.empty() || l.skipped) continue;
                (l.scope < 0 ? global : members[l.scope]).push_back(l.declares);
                if(l.scope < 0 && l.checked)
                {
                    const auto names = namesIn(l.t.substr(9));
                    if(!names.empty()) aliasOf[l.declares] = names[0];
                }
            }
            auto isScope = [&](const std::string& name) {
                for(const auto& s : scopes) if(s.name == name) return true;
                return false;
            };
            // Whether class `name` has the type member `member`, by itself or
            // from a base; a cimported class is taken at its word.
            std::function<bool(const std::string&, const std::string&, int)> memberOf =
                [&](const std::string& name, const std::string& member, int depth) -> bool {
                if(depth > 16 || has(curated, name)) return true;
                auto alias = aliasOf.find(name);
                if(alias != aliasOf.end() && alias->second != name && !isScope(name))
                    return memberOf(alias->second, member, depth + 1);
                for(size_t i = 0; i < scopes.size(); ++i)
                {
                    if(scopes[i].name != name) continue;
                    if(has(members[i], member)) return true;
                    for(const auto& b : scopes[i].bases)
                        if(memberOf(b, member, depth + 1)) return true;
                }
                return false;
            };
            // `self` is what the line itself declares: the class behind
            // `ctypedef PointCloud[T] PointCloud` has to come from elsewhere.
            auto visible = [&](const std::string& name, int scope, const std::string& self) {
                auto declared = [&](const std::vector<std::string>& v, bool here) {
                    return std::count(v.begin(), v.end(), name) > (here && name == self ? 1 : 0);
                };
                if(has(builtin, name) || has(imported, name) || declared(global, scope < 0))
                    return true;
                for(int i = scope; i >= 0; i = scopes[i].parent)
                {
                    if(has(scopes[i].params, name) || declared(members[i], i == scope)) return true;
                    for(const auto& b : scopes[i].bases)
                        if(memberOf(b, name, 0)) return true;
                }
                return false;
            };
            for(auto& l : lines)
            {
                if(!l.checked || l.skipped) continue;
                if(l.written) l.raw = std::string(l.ind, ' ') + l.t;
                std::string t = l.t;
                size_t unknownAt = 0;                        // in l.t: blanks keep the place
                for(size_t q = t.find('"'); q != std::string::npos; q = t.find('"', q))
                {
                    const size_t e = std::min(endOfLiteral(t, q), t.size() - 1);
                    t.replace(q, e - q + 1, std::string(e - q + 1, ' '));
                }
                const size_t first = t.rfind("ctypedef ", 0) == 0 ? 9 : 0;
                std::vector<std::string> params;             // of a method template
                {
                    const size_t open_ = findParamListOpen(t);
                    if(open_ != std::string::npos && open_ > 0 && t[open_-1] == ']' &&
                       t.compare(open_, 2, "(*") != 0)
                    {
                        int d = 0; size_t b = open_;
                        while(b > 0) { --b; if(t[b] == ']') ++d; else if(t[b] == '[' && --d == 0) break; }
                        params = namesIn(t.substr(b, open_ - b));
                    }
                }
                std::string unknown, why;
                if(!namesIn(t).empty() && namesIn(t)[0] == t) why = "of an unnamed type";
                int depth = 0;
                for(size_t i = first; i < t.size() && unknown.empty() && why.empty();)
                {
                    if(!isNameChar(t[i]))
                    {
                        if(t[i] == '(' || t[i] == '[') ++depth;
                        else if(t[i] == ')' || t[i] == ']') --depth;
                        ++i;
                        continue;
                    }
                    const size_t b = i;
                    while(i < t.size() && isNameChar(t[i])) ++i;
                    const std::string word = t.substr(b, i - b);
                    if(std::isdigit((unsigned char)word[0]) || has(keywords, word) ||
                       has(builtin, word) || (b > 0 && t[b-1] == '.'))
                        continue;
                    size_t a = i; while(a < t.size() && t[a] == ' ') ++a;
                    if(a < t.size() && t[a] == '[' && depth == 0)
                    {
                        // `T& at[T](size_t)`: a name, and its parameters
                        const size_t c = closing(t, a);
                        if(c != std::string::npos && c + 1 < t.size() && t[c+1] == '(' &&
                           t.compare(c + 1, 2, "(*") != 0)
                        {
                            i = c + 1;
                            continue;
                        }
                    }
                    size_t p = b; while(p > first && t[p-1] == ' ') --p;
                    if(p >= first + 5 && t.compare(p - 5, 5, "const") == 0)
                    { p -= 5; while(p > first && t[p-1] == ' ') --p; }
                    const bool opens = p == first || t[p-1] == '(' || t[p-1] == ',' || t[p-1] == '[';
                    const char next = a < t.size() ? t[a] : '\0';
                    const bool isType = isNameChar(next) || next == '*' || next == '&' || next == '.' ||
                        (opens && (next == ',' || next == ')' || next == ']' || next == '[')) ||
                        (next == '(' && (t.compare(a, 2, "(*") == 0 || (p > 0 && t[p-1] == '[')));
                    if(!isType) continue;
                    if(next == '[')
                    {
                        // `Handler[float, 2]`: an argument that is no type
                        const std::string args = t.substr(a + 1, closing(t, a) - a - 1);
                        bool starts = true;
                        for(size_t k = 0; k < args.size(); ++k)
                        {
                            if(args[k] == ' ') continue;
                            if(starts && (std::isdigit((unsigned char)args[k]) || args[k] == '-' ||
                                          args.compare(k, 4, "true") == 0 ||
                                          args.compare(k, 5, "false") == 0))
                                why = word + " takes a non-type template argument";
                            starts = args[k] == ',' || args[k] == '[';
                        }
                        if(!why.empty()) break;
                    }
                    if(has(params, word)) continue;
                    if(!visible(word, l.scope, l.declares))
                    {
                        // `char name[SIZE]`: an enumerator is a size
                        if(next == ']' && has(values, word)) continue;
                        unknown = word;
                        unknownAt = b;
                    }
                    else if(next == '.' && has(global, word))
                    {
                        std::string owner = word;
                        for(size_t e = a; e < t.size() && t[e] == '.' && unknown.empty();)
                        {
                            const size_t m = ++e;
                            while(e < t.size() && isNameChar(t[e])) ++e;
                            const std::string member = t.substr(m, e - m);
                            if(!memberOf(owner, member, 0)) unknown = owner + "." + member;
                            owner = member;
                        }
                    }
                }
                if(why.empty() && unknown.empty()) continue;
                if(why.empty() && unknown.find('.') == std::string::npos && l.written < 64)
                {
                    // #80: a typedef from another header is written out.
                    std::string type = foreignType(unknown);
                    std::vector<std::string> needs;
                    for(size_t k = type.find("std::"); k != std::string::npos; k = type.find("std::"))
                    {
                        type.erase(k, 5);
                        size_t e = k; while(e < type.size() && isNameChar(type[e])) ++e;
                        needs.push_back(type.substr(k, e - k));
                    }
                    bool usable = !type.empty() && type != unknown;
                    for(const auto& n : needs)               // the header's own `vector`
                        usable = usable && (has(imported, n) || !visible(n, l.scope, ""));
                    if(usable)
                    {
                        for(const auto& n : needs)
                        {
                            if(has(imported, n)) continue;
                            imported.push_back(n);
                            importLines.push_back("from " + moduleOf(n) + " cimport " + n);
                        }
                        replaceType(l.t, unknownAt, unknownAt + unknown.size(), type);
                        ++l.written;
                        changed = true;
                        continue;
                    }
                }
                if(why.empty()) why = "uses " + unknown + ", which this pxd does not declare";
                l.skipped = changed = true;
                l.raw = std::string(l.ind, ' ') + "# skipped: " + l.t + "  (" + why + ")";
            }
        }

        // One name, one kind: `struct any;` in one namespace and `class any`
        // in another are the same name to Cython.
        std::vector<std::string> classes;
        for(const auto& l : lines)
            if(l.scope < 0 && l.t.rfind("cdef cppclass ", 0) == 0) classes.push_back(l.declares);
        std::vector<std::string> out;
        for(auto& l : lines)
        {
            if(l.scope < 0 && l.t.rfind("cdef struct ", 0) == 0 && has(classes, l.declares))
                l.raw.replace(l.ind + 5, 6, "cppclass");
            // #81: there is no `struct X` in `typedef struct {...} X;`, and
            // Cython writes just that into the C++ unless told otherwise.
            if(l.scope < 0 && typedefNamed.count(l.declares))
                for(const std::string k : {"cdef struct ", "cdef enum ", "cdef union "})
                    if(l.raw.compare(l.ind, k.size(), k) == 0)
                        l.raw.replace(l.ind, 4, "ctypedef");
            // A @staticmethod line belongs to the declaration below it.
            if(l.skipped && !out.empty() &&
               out.back() == std::string(l.ind, ' ') + "@staticmethod")
                out.pop_back();
            out.push_back(l.raw);
        }
        writeBodies(out, text);
    }

    void autopxd_entity2(const cppast::cpp_entity& e, std::vector<std::string>& refLines, PxdNode* pxd_node)
    {
        bool isDefine;
        isDefine = cppast::is_definition(e);

        // print name and the kind of the entity
        if (!e.name().empty())
        {
            // 対象項目
            // fout_pxd << e.name();
        }
        else
        {
            // 変数がよくわからないとき(enum/struct の定義で "}" 後に定義するケース/using とかもここに入る)
            // fout_pxd << "<anonymous>";
            isAnonymous = true;
        }

        // 種類
        // include directive -> 
        // macro definition -> 
        // namespace
        // class
        // class template
        // function
        // member variable
        // member function
        // access specifier
        // fout_pxd << " (" << cppast::to_string(e.kind()) << ")" << "\n";
        // std::string pxd_line = "";
        /*
        switch(e.kind())
        {
            // cpp_entity_kind.hpp を参照
            case cppast::cpp_entity_kind::namespace_t:
                // cast to cpp_namespace
                auto& ns = static_cast<const cppast::cpp_namespace&>(e);
                // print whether or not it is inline
                if (ns.is_inline())
                {
                    // inline 関数?
                    // fout_pxd << " [inline]";
                }
                // fout_pxd << '\n';

                if(!namespace_str.empty())
                {
                    namespace_str += "::";
                }
                namespace_str += e.name();
                break;

            case cppast::cpp_entity_kind::macro_parameter_t:
            case cppast::cpp_entity_kind::macro_definition_t:
            case cppast::cpp_entity_kind::include_directive_t:
                break;

            case cppast::cpp_entity_kind::language_linkage_t:
                // fout_pxd << '\n';
                break;

            case cppast::cpp_entity_kind::namespace_alias_t:
            case cppast::cpp_entity_kind::using_directive_t:
            case cppast::cpp_entity_kind::using_declaration_t:
            case cppast::cpp_entity_kind::type_alias_t:
            case cppast::cpp_entity_kind::enum_t:
            case cppast::cpp_entity_kind::enum_value_t:
            case cppast::cpp_entity_kind::class_t:
            case cppast::cpp_entity_kind::access_specifier_t:
            case cppast::cpp_entity_kind::base_class_t:
            case cppast::cpp_entity_kind::variable_t:
            case cppast::cpp_entity_kind::member_variable_t:
            case cppast::cpp_entity_kind::bitfield_t:
            case cppast::cpp_entity_kind::function_parameter_t:
            case cppast::cpp_entity_kind::function_t:
            case cppast::cpp_entity_kind::member_function_t:
            case cppast::cpp_entity_kind::conversion_op_t:
            case cppast::cpp_entity_kind::constructor_t:
            case cppast::cpp_entity_kind::destructor_t:
            case cppast::cpp_entity_kind::friend_t:
            case cppast::cpp_entity_kind::template_type_parameter_t:
            case cppast::cpp_entity_kind::non_type_template_parameter_t:
            case cppast::cpp_entity_kind::template_template_parameter_t:
            case cppast::cpp_entity_kind::alias_template_t:
            case cppast::cpp_entity_kind::variable_template_t:
            case cppast::cpp_entity_kind::function_template_t:
            case cppast::cpp_entity_kind::function_template_specialization_t:
            case cppast::cpp_entity_kind::class_template_t:
            case cppast::cpp_entity_kind::class_template_specialization_t:
            case cppast::cpp_entity_kind::static_assert_t:
            case cppast::cpp_entity_kind::unexposed_t:
                break;

            // case cppast::cpp_entity_kind::count:
        }
        */

        // print whether or not it is a definition
        // if (cppast::is_definition(e))
        if (isDefine)
        {
            std::cout << "is_definition";
            std::cout << "\n";

            // define ?
            // 内部は?
            // fout_pxd << " [definition]";
            // pxd の記述として書き出す
            // e.kind() == "variant" + is_definition() == true
        }

        if (e.kind() == cppast::cpp_entity_kind::language_linkage_t)
        {
            std::cout << "language_linkage_t";
            std::cout << "\n";
            // pragma?

            // no need to print additional information for language linkages
        }
        else
        {
            pxd_generator generator(e);

            // fout_pxd << ": `" << generator.str() << '`' << '\n';
            // fout_pxd << '`' << generator.str() << '`' << '\n';
            // std::unique_ptr<pxd_generator> tmp_generator = new pxd_generator(e);

            // libclang で対処できない項目の対応
            auto parseGeneratorLists = ParseGenerator(generator.generatorLists());

            // stack か何かに突っ込んでおいて、このタイミングで解析する?
            // 行単位の解析
            // namespace_str, 
            // std::cout << "call autopxd_generator2 start.";
            // std::cout << "\n";
            // refLines.push_back(autopxd_generator2(e, generator.generatorLists(), indentCount, pxd_node));
            refLines.push_back(autopxd_generator2(e, parseGeneratorLists, indentCount, pxd_node));
            // TODO: Node 種類は内部で決める?
            // 行単位での解析のため、区切りが不明
            // declStack.push_back(autopxd_generator3(namespace_str, e, generator.generatorLists()));
            // autopxd_generator3(namespace_str, e, generator.generatorLists(), refNodes);
            // std::cout << "call autopxd_generator2 end.";
            // std::cout << "\n";

            // Node クラス側に分解処理を持たせる?
            // pxd_node.writeline(generator.generatorLists());
        }
    }

    // clang でのパラメータ分解で対処できなかった項目を対応する。
    // ex. Value で "}" などが入っているケース
    std::vector<IGenerator*> ParseGenerator(const std::vector<IGenerator*>& orgGeneratorLists)
    {
        // copy
        std::vector<IGenerator*> retGeneratorLists;
        std::vector<IGenerator*> tmpGeneratorLists(orgGeneratorLists.size()); // ちゃんと確保しておくこと
        std::copy(orgGeneratorLists.begin(), orgGeneratorLists.end(), tmpGeneratorLists.begin());
        // lineGeneratorStack Iterator
        for(auto itr = tmpGeneratorLists.begin(); itr != tmpGeneratorLists.end(); ++itr)
        {
            // Debug
            std::cout << (*itr)->GetType();
            std::cout << " \"";
            std::cout << (*itr)->GetString();
            std::cout << "\"\n";

            // libclangTool で分解しきれなかった項目の対応
            // "{", "}", ",", ""
            std::string parseStr = (*itr)->GetString();
            std::string delimiter = "}";
            size_t pos = 0;
            std::string token;
            // while ((pos = parseStr.find(delimiter)) != std::string::npos) 
            if ((pos = parseStr.find(delimiter)) != std::string::npos) 
            {
                while((pos = parseStr.find(delimiter)) != std::string::npos) 
                {
                    token = parseStr.substr(0, pos);
                    std::cout << "token: " << token << std::endl;
                    if(token != parseStr)
                    {
                        // 文字の不一致
                        IGenerator* parseGenerator = *itr;
                        parseGenerator->SetString(token.c_str());
                        retGeneratorLists.push_back(parseGenerator);

                        IGenerator* parseGenerator2 = new PunctuationGenerator();
                        parseGenerator2->SetString(delimiter.c_str());
                        retGeneratorLists.push_back(parseGenerator2);

                        // 
                        parseStr.erase(0, pos + delimiter.length());
                    }
                }
            }
            else
            {
                retGeneratorLists.push_back(*itr);
            }
            // std::cout << s << std::endl;
        }
        return retGeneratorLists;
    }

    // 特殊対応
    // header
    // standard c header list
    std::vector<std::string> c_header_lists { "<errno.h>", "<float.h>", "<limits.h>", "<locale.h>", "<math.h>", "<setjmp.h>", "<signal.h>", "<stddef.h>", "<stdint.h>", "<stdio.h>", "<stdlib.h>", "<string.h>", "<time.h>" };
    // standard c++ header list
    std::vector<std::string> cpp_header_lists { "<algorithm>", "<cast>", "<complex>", "<deque>", "<forward_list>", "<functional>", "<iterator>", "<limits>", "<list>", "<map>", "<memory>", "<pair>", "<queue>", "<set>", "<stack>", "<string>", "<typeindex>", "<typeinfo>", "<unordered_map>", "<unordered_set>", "<utility>", "<vector>" };
    // posix header list
    std::vector<std::string> posix_header_lists { "<dlfcn.h>", "<fcntl.h>", "<sys/ioctl.h>", "<sys/mman.h>", "<sys/resource.h>", "<sys/select.h>", "<signal.h>", "<sys/stat.h>", "<stdio.h>", "<stdlib.h>", "<strings.h>", "<sys/time.h>", "<sys/types.h>", "<unistd.h>", "<sys/wait.h>" };
    // reject header list
    // std::vector<std::string> reject_header_lists { "<windows.h>" };
    // cimport <cinttypes>
    // cimport <cstddef>
    // cimport <cstring>
    // cimport <ostream>

    // c header 読み出し+
    // c - stdint 読み込み時に展開する定義
    // cython が使用する標準で定義されている型情報リスト
    // uint32_t 等が使用されている時の対応はどうするか
    // from libc.stdint cimport int8_t
    // from libc.stdint cimport uint32_t
    // :
    // Symbols exported by Cython's `libc.stdint`. NOTE: size_t is NOT one of
    // them (it lives in libc.stddef), so it must not be listed here.
    std::vector<std::string> cstd_type_lists { "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t" };

    // cpp header 読み出し+
    // memory 呼び出し時の
    // cpp ファイルの定義として使用する型定義を追加
    std::vector<std::string> cpp_type_lists { "bool", "nullptr_t", "nullptr" };
    std::vector<std::string> cpp_memory_import_lists { "unique_ptr", "shared_ptr", "weak_ptr" };

    // class 内の Enum 値を使用する場合は?(定義が後になるケース?[あるかどうかも調査]の対応)
    // operator function の対応についてどうするか。

    // 文字列置き換え
    void myReplace(std::string& str,
               const std::string& oldStr,
               const std::string& newStr)
    {
        std::string::size_type pos = 0u;
        while((pos = str.find(oldStr, pos)) != std::string::npos)
        {
            str.replace(pos, oldStr.length(), newStr);
            pos += newStr.length();
        }
    }

    // myReplace for a qualifier (`n::`, `::n::`, `Outer::`), which has to be a
    // whole name: the `n::` of `In::Q` is not the namespace n (#84). Nor is
    // the one in `other::n::X`, which is another namespace's.
    void replaceQualifier(std::string& str, const std::string& qualifier,
                          const std::string& newStr)
    {
        const bool global = qualifier.compare(0, 2, "::") == 0;
        for(size_t pos = 0; (pos = str.find(qualifier, pos)) != std::string::npos;)
        {
            const char before = pos > 0 ? str[pos-1] : ' ';
            const bool inName = isNameChar(before) && !(global && afterKeyword(str, pos));
            const bool nested = !global && newStr.empty() && before == ':';
            if(inName || nested || (global && before == '>')) { ++pos; continue; }
            str.replace(pos, qualifier.size(), newStr);
            pos += newStr.size();
        }
    }

    // `const::n::X`: the token stream drops the blank before a global `::`.
    static bool afterKeyword(const std::string& s, size_t end)
    {
        size_t b = end; while(b > 0 && isNameChar(s[b-1])) --b;
        const std::string word = s.substr(b, end - b);
        return word == "const" || word == "typename" || word == "struct" ||
               word == "class" || word == "enum" || word == "union";
    }

    // The per-token emitters glue keywords/punctuation together without regard
    // for spacing, producing artefacts like `voidconst*` or `area()const`.
    // normalizeDeclSpacing applies a few conservative, idempotent fixes so the
    // generated declaration reads as valid Cython. It only inserts spaces; it
    // never removes type information.
    // Normalize spacing while preserving the leading indentation (and any
    // leading decorator lines that end in a newline).
    std::string normalizeDeclIndented(const std::string& s)
    {
        std::string::size_type body = s.find_last_of('\n');
        std::string::size_type start = (body == std::string::npos) ? 0 : body + 1;
        std::string::size_type firstNonSpace = s.find_first_not_of(" \t", start);
        if(firstNonSpace == std::string::npos) return s;
        std::string decl = normalizeDeclSpacing(s.substr(firstNonSpace));
        // 名前空間ブロック内では型は非修飾で参照する。
        decl = stripNamespaceQualifiers(decl);
        return s.substr(0, firstNonSpace) + decl;
    }

    std::string normalizeDeclSpacing(std::string s)
    {
        // `<letter>const`  -> `<letter> const`   (e.g. voidconst, Pointconst)
        // `const<letter>`  -> `const <letter>`   (e.g. constvoid)
        // The scan must respect WORD BOUNDARIES. Searching for "const" anywhere
        // corrupted every identifier that merely contains it: `reconstruct`
        // became `re ruct` (a space either side, then dropValueParamConst ate
        // the middle), `constant_value` became `ant_value`, `const_pointer`
        // became `const _pointer` — silently, in output cython then rejected.
        // Only a glued KEYWORD is split, i.e. exactly one side is an
        // identifier character; both sides means we are inside a longer name.
        auto identChar = [](char c) {
            return std::isalnum((unsigned char)c) != 0 || c == '_';
        };
        for(std::string::size_type i = s.find("const"); i != std::string::npos;
            i = s.find("const", i + 1))
        {
            bool prevIdent = i > 0 && identChar(s[i - 1]);
            bool nextIdent = i + 5 < s.size() && identChar(s[i + 5]);
            // Only the `<type>const` direction is splittable. `const<letter>`
            // is genuinely ambiguous — `constvoid` and `constant_value` /
            // `const_pointer` / `constructor` look identical from here — and
            // splitting it corrupted the names: `constant_value` became
            // `const ant_value` and then, via dropValueParamConst, `ant_value`.
            // libclang prints the keyword before the type with a separator, so
            // there is nothing real to recover on that side.
            if(prevIdent && !nextIdent)
            {
                // ... unless the header has that very name: `bool is_const()`
                std::string::size_type b = i;
                while(b > 0 && identChar(s[b - 1])) --b;
                if(namesEndingInConst.count(s.substr(b, i + 5 - b))) continue;
                s.insert(i, " "); i++;
            }
        }
        // `)const` -> `) const`
        myReplace(s, ")const", ") const");
        // `,` between params -> `, ` for readability
        myReplace(s, ",", ", ");
        // collapse any accidental double spaces produced above
        myReplace(s, "  ", " ");
        // a removed leading keyword (explicit/virtual) can leave a leading space
        while(!s.empty() && (s.front() == ' ' || s.front() == '\t'))
            s.erase(s.begin());

        // Cython knows neither `volatile` nor `restrict`; the Python
        // implementation drops them.
        for(const std::string word : {"volatile", "__restrict__", "__restrict"})
        for(std::string::size_type i = s.find(word); i != std::string::npos;
            i = s.find(word, i))
        {
            if((i > 0 && identChar(s[i-1])) ||
               (i + word.size() < s.size() && identChar(s[i+word.size()])))
            { i += word.size(); continue; }
            s.erase(i, word.size());
            if(i > 0 && s[i-1] == ' ') s.erase(--i, 1);
            else if(i < s.size() && s[i] == ' ') s.erase(i, 1);
        }

        // East-const -> west-const. cppast/libclang prints `T const&` / `T const*`
        // but Cython only accepts `const T&` / `const T*`. Rewrite a parameter
        // type `<TYPE> const<&|*>` to `const <TYPE><&|*>`. (A trailing method
        // `... ) const` has no following &/* so is left untouched.)
        s = eastConstToWest(s);

        // Drop a top-level `const` on a by-value parameter: libclang prints
        // `T const name` for `const T name`; the const is meaningless on a value
        // parameter and Cython rejects the `T const name` form. Detected as
        // " const " immediately followed by an identifier char and NOT by &/*
        // (those were handled above). Turn `<word> const <word>` into
        // `<word> <word>`.
        s = dropValueParamConst(s);

        // Cython requires the modifier order `nogil const` for a const method,
        // not `const nogil`. Our emitters append ` nogil` after the (trailing)
        // method `const`, producing the invalid `... const nogil`; swap it.
        myReplace(s, " const nogil", " nogil const");

        // `= default` / `= delete` are not valid in a .pxd; drop them (in both
        // the spaced and glued forms the emitters can produce).
        myReplace(s, " = default", "");
        myReplace(s, " = delete", "");
        myReplace(s, "=default", "");
        myReplace(s, "=delete", "");

        // `std::` is not used in Cython; the matching type is cimported plain
        // (e.g. `from libcpp.string cimport string`). Strip the qualifier.
        // Not where the header declares a class of the same name: what stays
        // qualified does not resolve, and is reported (#74).
        for(size_t k = s.find("std::"); k != std::string::npos; k = s.find("std::", k))
        {
            size_t e = k + 5; while(e < s.size() && isNameChar(s[e])) ++e;
            if(std::find(currentClassNames.begin(), currentClassNames.end(),
                         s.substr(k + 5, e - k - 5)) != currentClassNames.end())
                k = e;
            else
                s.erase(k, 5);
        }
        // Everything in an extern block is extern.
        while(s.rfind("extern ", 0) == 0) s.erase(0, 7);
        return s;
    }

    // Index of the '(' that opens the PARAMETER LIST of an emitted declaration,
    // or npos when the line declares no callable. Brackets are tracked so a
    // template argument (`vector[pair[int, int]] f(...)`) cannot be mistaken for
    // one, and `operator()` is stepped over so its own parentheses do not read
    // as the parameter list.
    static std::string::size_type findParamListOpen(const std::string& t)
    {
        // NOTE: only square brackets are tracked. By the time this pass runs
        // #33 has rewritten every template `<...>` to `[...]`, so the only `<`
        // left in a declaration is an OPERATOR NAME — counting it as an open
        // angle bracket made `operator<` and `operator<=` look like they had
        // no parameter list at all, and they were then silently skipped while
        // `operator>=` beside them got its `except +`.
        int square = 0;
        for(std::string::size_type i = 0; i < t.size(); ++i)
        {
            char c = t[i];
            if(c == '[') ++square;
            else if(c == ']') { if(square) --square; }
            else if(c == '(' && square == 0)
            {
                static const std::string opWord = "operator";
                std::string::size_type ow = i - opWord.size();
                if(i >= opWord.size() &&
                   t.compare(ow, opWord.size(), opWord) == 0 &&
                   // ...and `operator` must START a token: without this,
                   // `myoperator(int)` matched and was silently skipped.
                   (ow == 0 || !(std::isalnum(static_cast<unsigned char>(t[ow - 1]))
                                 || t[ow - 1] == '_')))
                {
                    // `operator()(args)`: skip this pair, the next '(' is it.
                    std::string::size_type close = t.find(')', i);
                    if(close == std::string::npos) return std::string::npos;
                    i = close;
                    continue;
                }
                return i;
            }
        }
        return std::string::npos;
    }

    // True when the declaration's RETURN TYPE is a non-const lvalue reference
    // (`T&`), the case `except +` must not touch. The return type is whatever
    // precedes the function name, so the name is consumed backwards from the
    // parameter list: an optional `[T, ...]` member-template list, then the
    // identifier (or an `operator` spelling with its symbols).
    static bool returnsMutableReference(const std::string& t,
                                        std::string::size_type paramOpen)
    {
        std::string::size_type i = paramOpen;
        // member function template: `T& at[T](size_t)`
        if(i > 0 && t[i - 1] == ']')
        {
            int depth = 0;
            while(i > 0)
            {
                --i;
                if(t[i] == ']') ++depth;
                else if(t[i] == '[') { if(--depth == 0) break; }
            }
        }
        // the name itself
        while(i > 0 && (std::isalnum(static_cast<unsigned char>(t[i - 1])) ||
                        t[i - 1] == '_' || t[i - 1] == '~'))
            --i;
        // an operator name carries symbols before the `operator` word
        static const std::string opWord = "operator";
        std::string::size_type j = i;
        while(j > 0 && std::string("[]<>=!+-*/%&|^~()").find(t[j - 1]) != std::string::npos)
            --j;
        if(j >= opWord.size() && t.compare(j - opWord.size(), opWord.size(), opWord) == 0)
            i = j - opWord.size();

        std::string ret = t.substr(0, i);
        while(!ret.empty() && (ret.back() == ' ' || ret.back() == '\t')) ret.pop_back();
        if(ret.empty()) return false;              // constructor / destructor
        if(ret.back() != '&') return false;
        return ret.rfind("const ", 0) != 0;
    }

    // Move a `const` that qualifies a pointer/reference parameter type to the
    // front: `Foo const&` -> `const Foo&`, `Foo[T] const*` -> `const Foo[T]*`.
    std::string eastConstToWest(std::string s)
    {
        const std::string needle = " const";
        std::string::size_type pos = 0;
        while((pos = s.find(needle, pos)) != std::string::npos)
        {
            std::string::size_type after = pos + needle.size();
            // only convert when const qualifies a pointer/reference here, or
            // the elements of an array
            const bool ofArray = constBeforeArray(s, pos, after);
            if(after >= s.size() || (s[after] != '&' && s[after] != '*' && !ofArray))
            {
                pos = after;
                continue;
            }
            // find the start of the type token preceding " const"
            // (letters, digits, _, ::, and bracket-balanced template args,
            // spaces). Template args can still be in their C++ `<...>`
            // spelling at this point — the #33 angle->square pass runs later
            // — so both bracket alphabets balance here.
            std::string::size_type start = pos;
            int bracket = 0;
            while(start > 0)
            {
                char c = s[start - 1];
                if(c == ']' || c == '>') { bracket++; start--; continue; }
                if(c == '[' || c == '<') { if(bracket==0) break; bracket--; start--; continue; }
                if(bracket > 0) { start--; continue; }
                if(std::isalnum((unsigned char)c) || c == '_' || c == ':' || c == ' ')
                {
                    start--; continue;
                }
                break;
            }
            // trim leading spaces of the captured type
            while(start < pos && s[start] == ' ') start++;
            // a specifier is no part of the type: `extern char const* f()`
            for(bool more = true; more;)
            {
                more = false;
                for(const char* spec : { "extern ", "static ", "inline ", "constexpr ",
                                         "virtual ", "ctypedef " })
                {
                    const std::string word = spec;
                    if(s.compare(start, word.size(), word) != 0) continue;
                    start += word.size();
                    more = true;
                }
            }
            std::string type = s.substr(start, pos - start);
            // rebuild: <prefix> + "const " + <type> + <suffix(&/*...)>
            s = s.substr(0, start) + "const " + type + s.substr(after);
            pos = start + std::string("const ").size() + type.size();
        }
        return s;
    }

    // Whether the ` const` that ends at `after` belongs to array elements:
    // `double const in[2]`, `double const[2]`, `float const(* v)[3]`. The const
    // of a pointer (`char* const names[]`) follows no type name, and stays.
    static bool constBeforeArray(const std::string& s, size_t pos, size_t after)
    {
        if(pos == 0 || !(isNameChar(s[pos-1]) || s[pos-1] == ']' || s[pos-1] == '>'))
            return false;
        size_t p = after;
        while(p < s.size() && s[p] == ' ') ++p;
        if(p < s.size() && s[p] == '(')
            return p + 1 < s.size() && (s[p+1] == '*' || s[p+1] == '&');
        const size_t name = p;
        while(p < s.size() && isNameChar(s[p])) ++p;
        if((p > name && p - name == 8 && s.compare(name, 8, "operator") == 0) ||
           (name == after && p > name))                 // ` constant[2]`
            return false;
        while(p < s.size() && s[p] == ' ') ++p;
        if(p >= s.size() || s[p] != '[') return false;
        const size_t close_ = s.find(']', p);
        return close_ != std::string::npos &&           // `T const get[T](...)`
               (close_ + 1 >= s.size() || s[close_ + 1] != '(');
    }

    // Drop a meaningless top-level `const` on a by-value parameter:
    // `mz_uint32 const decomp_flags` -> `mz_uint32 decomp_flags`. Only removes
    // ` const ` when both neighbours are identifier characters (i.e. it sits
    // between a type and a parameter name), so pointer/reference consts (already
    // moved west) and trailing method `const` are untouched.
    //
    // Outside a parameter list the same spelling is a VARIABLE or a field
    // (`bool const PCAP_REPLAY = true`), where the const is the whole point:
    // dropped, a constant was declared as assignable. That one moves west.
    std::string dropValueParamConst(std::string s)
    {
        const std::string needle = " const ";
        std::string::size_type pos = 0;
        while((pos = s.find(needle, pos)) != std::string::npos)
        {
            bool prevIdent = pos > 0 &&
                (std::isalnum((unsigned char)s[pos-1]) || s[pos-1] == '_');
            std::string::size_type after = pos + needle.size();
            bool nextIdent = after < s.size() &&
                (std::isalnum((unsigned char)s[after]) || s[after] == '_');
            // skip if 'const' is actually 'west' already (prev is '(' or ',' or
            // space) — handled by requiring prevIdent (a type token precedes).
            // `ctypedef const double* p`: no type precedes, so nothing to move
            std::string::size_type word = pos;
            while(word > 0 && isNameChar(s[word-1])) --word;
            const std::string prev = s.substr(word, pos - word);
            if(prev == "ctypedef" || prev == "extern" || prev == "static" ||
               prev == "inline" || prev == "constexpr" || prev == "virtual")
                prevIdent = false;
            if(prevIdent && nextIdent)
            {
                s.erase(pos, std::string(" const").size()); // leave one space
                const std::string before = s.substr(0, pos);
                if(before.find_first_of("([#=") == std::string::npos &&
                   before.rfind("cdef ", 0) != 0 &&
                   before.rfind("ctypedef ", 0) != 0 &&
                   before.rfind("const ", 0) != 0)
                {
                    // after a storage specifier, which other passes remove
                    std::string::size_type at = 0;
                    for(const char* spec : { "extern ", "static ", "inline ", "constexpr " })
                        if(before.compare(at, std::string(spec).size(), spec) == 0)
                            at += std::string(spec).size();
                    s.insert(at, "const ");
                }
            }
            else
            {
                pos = after;
            }
        }
        return s;
    }

    // Inside a `cdef extern from ... namespace "demo"` block, types must be
    // referred to unqualified. Strip the leading `demo::` (and any nested
    // namespace) qualifier from a declaration. Removes the longest open
    // namespace prefix first (e.g. `a::b::` before `a::`) so nested namespaces
    // collapse fully. Does not touch the class scope qualifiers we intentionally
    // keep elsewhere.
    std::string stripNamespaceQualifiers(std::string s)
    {
        if(!currentNamespaceNames.empty())
        {
            // build "a::b::" from outermost..innermost, then progressively shorter.
            std::string full;
            for(const auto& n : currentNamespaceNames) full += n + "::";
            // try full prefix, then drop the outermost segment and retry.
            std::vector<std::string> prefixes;
            prefixes.push_back(full);
            for(size_t i = 0; i < currentNamespaceNames.size(); ++i)
            {
                std::string p;
                for(size_t j = i; j < currentNamespaceNames.size(); ++j)
                    p += currentNamespaceNames[j] + "::";
                if(!p.empty()) prefixes.push_back(p);
            }
            for(const auto& p : prefixes)
            {
                // PCL spells self-references with a global qualifier
                // (`shared_ptr< ::pcl::PCLPointField>`); try the `::`-prefixed
                // form FIRST or plain removal would strand a dangling `::`.
                replaceQualifier(s, "::" + p, "");
                replaceQualifier(s, p, "");
            }
        }
        // Convert a class scope to Cython's dot spelling (`PCLHeader::Ptr` ->
        // `PCLHeader.Ptr`). currentClassNames is a classes-seen-so-far list,
        // not a scope stack, so plain deletion here broke references OUTSIDE
        // the class (`using HeaderPtr = PCLHeader::Ptr;` at namespace scope
        // became the undefined bare `Ptr`). The dot form is verified valid in
        // BOTH positions — at namespace scope and inside the class's own body
        // (`Status.Code get()` within `cdef cppclass Status`) — so no
        // context tracking is needed.
        for(const auto& c : currentClassNames)
        {
            replaceQualifier(s, c + "::", c + ".");
        }
        return s;
    }

    // IGenerator 継承
    std::string autopxd_generator2(const cppast::cpp_entity& e, const std::vector<IGenerator*>& generatorLists, int indentCount, PxdNode* node)
    {
        for(auto* g : generatorLists)
        {
            const std::string word = g->GetString();
            if(word.size() > 5 && word.compare(word.size() - 5, 5, "const") == 0 &&
               std::all_of(word.begin(), word.end(), isNameChar))
                namesEndingInConst.insert(word);
        }
        std::string retStr = "";
        std::string indentSpace = "";
        const std::string indentBaseSpace = "    ";
        for(int i = 0; i < indentCount;i++)
        {
            indentSpace += indentBaseSpace;
        }

        if(e.kind() == cppast::cpp_entity_kind::include_directive_t)
        {
            std::cout << "include_directive_t";
            std::cout << "\n";

            // TODO : Cython が標準で対応できないヘッダファイルに関しては、再帰的にヘッダを解析していく仕組みを実装する?
            // 現時点での対応は面倒なため、対応しないことにする
            std::string importDef = "";
            std::string line_generator = "";

            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                // line_generator += (*itr)->GetType();
                line_generator += (*itr)->GetString();
            }

            importDef = line_generator;
            bool isStandard = false;

            // standard header list
            // start
            // 標準 C/C++ ヘッダファイルかどうかチェックする。
            for(auto itr = c_header_lists.begin(); itr != c_header_lists.end(); ++itr)
            {
                // '標準C header check'
                if(std::string::npos != importDef.find(*itr))
                {
                    std::string repace_c_import_header = *itr;
                    myReplace(repace_c_import_header, "<", "");
                    myReplace(repace_c_import_header, ">", "");

                    // cimport の対応
                    std::string repace_c_import = "";
                    // TODO : 取り出したい内容が ファイル名と一致していないケースもあるので注意して実装する。
                    // libc.<module> cimport の対象シンボル一覧。ヘッダ名そのもの
                    // (例: stddef) は import 可能なシンボルではないため、提供する
                    // 型名へ展開する必要がある。
                    const std::vector<std::string>* import_symbols = nullptr;
                    std::vector<std::string> stddef_type_lists { "size_t", "ptrdiff_t", "wchar_t" };
                    std::vector<std::string> time_type_lists { "time_t" };
                    std::vector<std::string> stdio_type_lists { "FILE" };
                    if (repace_c_import_header == "stdint.h")
                    {
                        import_symbols = &cstd_type_lists;
                    }
                    else if (repace_c_import_header == "stddef.h")
                    {
                        import_symbols = &stddef_type_lists;
                    }
                    else if (repace_c_import_header == "time.h")
                    {
                        import_symbols = &time_type_lists;
                    }
                    else if (repace_c_import_header == "stdio.h")
                    {
                        import_symbols = &stdio_type_lists;
                    }

                    if (import_symbols != nullptr)
                    {
                        // module 名は basename から ".h" を除いたもの。
                        std::string module = repace_c_import_header;
                        myReplace(module, ".h", "");
                        for(auto itr2 = import_symbols->begin(); itr2 != import_symbols->end(); ++itr2)
                        {
                            repace_c_import += "from libc.";
                            repace_c_import += module;
                            repace_c_import += " ";
                            repace_c_import += "cimport ";
                            repace_c_import += *itr2;
                            repace_c_import += "\n";
                        }
                    }
                    else
                    {
                        repace_c_import = "from libc." + repace_c_import_header + " " + "cimport " + repace_c_import_header;
                    }

                    myReplace(importDef, *itr, repace_c_import);
                    isStandard = true;
                    break;
                }
            }

            for(auto itr = cpp_header_lists.begin(); itr != cpp_header_lists.end(); ++itr)
            {
                // '標準 C++ header check'
                if(std::string::npos != importDef.find(*itr))
                {
                    std::string repace_cpp_import_header = *itr;
                    myReplace(repace_cpp_import_header, "<", "");
                    myReplace(repace_cpp_import_header, ">", "");

                    // cimport の対応
                    std::string repace_cpp_import = "";
                    if(repace_cpp_import_header == "memory")
                    {
                        // memory なら unique_ptr とか?
                        for(auto itr2 = cpp_memory_import_lists.begin(); itr2 != cpp_memory_import_lists.end(); ++itr2)
                        {
                            repace_cpp_import += "from libcpp.";
                            repace_cpp_import += repace_cpp_import_header;
                            repace_cpp_import += " ";
                            repace_cpp_import += "cimport ";
                            repace_cpp_import += *itr2;
                            repace_cpp_import += "\n";
                        }
                    }
                    else
                    {
                        // TODO : 取り出したい内容が ファイル名と一致していないケースもあるので注意して実装する。
                        repace_cpp_import = "from libcpp." + repace_cpp_import_header + " " + "cimport " + repace_cpp_import_header;
                    }

                    myReplace(importDef, *itr, repace_cpp_import);
                    isStandard = true;
                    break;
                }
            }

            for(auto itr = posix_header_lists.begin(); itr != posix_header_lists.end(); ++itr)
            {
                // 'posix header check'
                if(std::string::npos != importDef.find(*itr))
                {
                    // `from posix.sys.types cimport sys.types` never was
                    // valid; posix.types is imported by the names used.
                    return retStr;
                }
            }
            // end

            // custom header list?

            if(isStandard)
            {
                // ".h" remove
                myReplace(importDef, ".h", "");
                myReplace(importDef, "#include", "");
                // "/" to "."
                std::replace(importDef.begin(), importDef.end(), '/', '.');
                // "\"" remove
                myReplace(importDef, "\"", "");
                importDef += "\n";
                retStr = importDef;
            }
            else
            {
                // 非標準ヘッダ (`#include <ostream>` や `#include "foo/bar.h"`)。
                // Cython は任意の C/C++ ヘッダを cimport できず、`cimport
                // <ostream>` のような出力は構文エラーになる。これらは宣言が
                // `cdef extern from` ブロックで直接賄われるため、import 行は
                // 出力しない(スキップ)。
                retStr = "";
            }
        }
        else if(e.kind() == cppast::cpp_entity_kind::type_alias_t)
        {
            // typedef
            std::cout << "type_alias_t";
            std::cout << "\n";

            const bool isFunctionType =
                static_cast<const cppast::cpp_type_alias&>(e).underlying_type().kind()
                == cppast::cpp_type_kind::function_t;
            {
                // `typedef int mat[2][3];`: the token loop below loses the
                // dimensions, which made `mat` a plain int.
                const cppast::cpp_type* t =
                    &static_cast<const cppast::cpp_type_alias&>(e).underlying_type();
                std::string dims;
                while(t->kind() == cppast::cpp_type_kind::array_t)
                {
                    const auto& array = static_cast<const cppast::cpp_array_type&>(*t);
                    std::string size;
                    if(array.size())
                    {
                        const auto& expr = array.size().value();
                        size = expr.kind() == cppast::cpp_expression_kind::literal_t
                            ? static_cast<const cppast::cpp_literal_expression&>(expr).value()
                            : static_cast<const cppast::cpp_unexposed_expression&>(expr)
                                  .expression().as_string();
                    }
                    dims += "[" + size + "]";
                    t = &array.value_type();
                }
                if(!dims.empty())
                    return normalizeDeclIndented(indentSpace + "ctypedef " +
                                                 cppast::to_string(*t) + " " + e.name() +
                                                 dims) + "\n";
            }

            std::string typeAliasDef   = "";
            std::string typeAliasName  = "";
            std::string typeAliasValue = "";
            std::string typeIdentifierName = "";
            std::string typeVariantName = "";
            std::string typeCallbackDefineName = "";
            // 非callback の右辺型を順序通りに連結する蓄積先。
            // テンプレート (`Foo<A, B>`) は Cython の `Foo[A, B]` へ変換する。
            std::string typeRhs = "";

            typeAliasDef += indentSpace;

            // callback 定義の場合の対応はどうする?
            //
            bool isDefineStart = false;
            bool isCallbackDefine = false;
            bool isPunctuation = false;
            bool rhsSawPointer = false;  // 右辺で '*' を見たか(ポインタconst判定用)
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";
                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    std::string tmpKeyword = sa->GetString();
                    // 接頭字
                    if(tmpKeyword == "static")
                    {
                        typeAliasName += "@staticmethod";
                        typeAliasName += "\n";
                        typeAliasName += indentSpace;
                        continue;
                    }

                    if(isDefineStart == true)
                    {
                        // 変数の戻り値定義
                        if(isPunctuation == false)
                        {
                            /*
                            if(tmpKeyword == "int")
                            {
                                typeAliasName += "@cython.returns(cython.int)";
                                typeAliasName += "\n";
                            }
                            else if(tmpKeyword == "float")
                            {
                                typeAliasName += "@cython.returns(cython.float)";
                                typeAliasName += "\n";
                            }
                            else if(tmpKeyword == "double")
                            {
                                typeAliasName += "@cython.returns(cython.double)";
                                typeAliasName += "\n";
                            }
                            else if(tmpKeyword == "void")
                            {
                                typeAliasName += "@cython.returns(cython.double)";
                                typeAliasName += "\n";
                            }
                            else
                            {
                                // 定義しない。(不明なため)
                            }
                            */
                            // int

                            typeAliasName += tmpKeyword;
                            typeCallbackDefineName += tmpKeyword;
                            // 非callback の右辺型キーワード(void/const/unsigned…)を
                            // 順序通り typeRhs に積む。ただし `*` の後に来る const
                            // (ポインタ自体の const: `void *const`)は Cython に
                            // 表現がないため捨てる。
                            if(!isCallbackDefine)
                            {
                                if(tmpKeyword == "const" && rhsSawPointer)
                                {
                                    // pointer-const: drop
                                }
                                else
                                {
                                    if(!typeRhs.empty() && typeRhs.back() != '*' &&
                                       typeRhs.back() != '[' && typeRhs.back() != ' ')
                                        typeRhs += " ";
                                    typeRhs += tmpKeyword;
                                }
                            }
                        }
                        else
                        {
                            // TODO: ここに入る時点でコールバック関数の定義として扱えないか?
                            // 関数の呼び出し変数の型情報
                            if(tmpKeyword == "int")
                            {
                            }
                            else if(tmpKeyword == "float")
                            {
                            }
                            else if(tmpKeyword == "double")
                            {
                            }
                            typeAliasName += tmpKeyword;
                            typeCallbackDefineName += tmpKeyword;
                        }
                    }
                    continue;
                }

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpPunctuation = sb->GetString();
                    if(tmpPunctuation == "(")
                    {
                        // `typedef void cb(int);`: no `(*` for the name to
                        // stand behind, it goes before the parameters.
                        if(isFunctionType && !isCallbackDefine)
                        {
                            typeCallbackDefineName += " " + typeIdentifierName;
                            isCallbackDefine = true;
                        }
                        isPunctuation = true;
                        typeCallbackDefineName += tmpPunctuation;
                    }
                    // using 名称 =
                    else if(tmpPunctuation == ")")
                    {
                        isPunctuation = false;
                        if(!isCallbackDefine)
                        {
                            typeCallbackDefineName += typeIdentifierName;
                            isCallbackDefine = true;
                        }
                        typeCallbackDefineName += tmpPunctuation;
                    }
                    else if(tmpPunctuation == "=")
                    {
                        isDefineStart = true;
                    }
                    else if(tmpPunctuation == ";")
                    {
                    }
                    else if(tmpPunctuation == "*")
                    {
                        typeCallbackDefineName += tmpPunctuation;
                        // ポインタ型 typedef の `*` を右辺に取り込む
                        // (`typedef void* voidp` -> `ctypedef void* voidp`)。
                        if(isDefineStart && !isCallbackDefine)
                        {
                            typeRhs += "*";
                            rhsSawPointer = true;
                        }
                    }
                    else if(tmpPunctuation == "<")
                    {
                        // テンプレート開始: Foo<...> -> Foo[...]
                        // Inside a function-pointer typedef's PARAMETER LIST
                        // the brackets were dropped entirely, gluing the
                        // argument onto the template name
                        // (`shared_ptr<pcl::PointCloud<pcl::PointXYZ>>` came
                        // out as `shared_ptrpcl::PointCloud[pcl::PointXYZ]`).
                        if(isPunctuation) typeCallbackDefineName += "[";
                        else              typeRhs += "[";
                    }
                    else if(tmpPunctuation == ">")
                    {
                        // テンプレート終了
                        if(isPunctuation) typeCallbackDefineName += "]";
                        else              typeRhs += "]";
                    }
                    else
                    {
                        typeAliasName += tmpPunctuation;
                        typeCallbackDefineName += tmpPunctuation;
                    }
                    continue;
                }

                IdentifierGenerator *sc = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sc != nullptr)
                {
                    typeIdentifierName = sc->GetString();
                    continue;
                }

                TokenGenerator *sd = dynamic_cast<TokenGenerator*>(*itr);
                if(sd != nullptr)
                {
                    std::string tmpToken = sd->GetString();
                    if(tmpToken == " ")
                    {
                        continue;
                    }
                    // 右辺(= の後)の型トークンは順序通りに連結する。複数トークン
                    // (`VectorD` と `ScalarT, dimension_t`)が上書きされないよう
                    // typeVariantName ではなく typeRhs に積む。直前が識別子文字
                    // なら空白を挟む(`unsigned long` 等)。`[`/`*` の直後は挟まない。
                    if(isDefineStart)
                    {
                        if(!typeRhs.empty())
                        {
                            char b = typeRhs.back();
                            if(b != '[' && b != '*' && b != ' ')
                                typeRhs += " ";
                        }
                        typeRhs += tmpToken;
                    }
                    typeVariantName = tmpToken;
                    typeCallbackDefineName += tmpToken;
                    continue;
                }

                typeAliasName += (*itr)->GetString();
                typeCallbackDefineName += (*itr)->GetString();
            }
            // ****

            typeAliasDef += "ctypedef ";
            // typeAliasDef += "my_union_u";
            // typeAliasDef += "hogehoge ";
            if(isCallbackDefine)
            {
                // callback の対応
                typeAliasDef += typeCallbackDefineName;
            }
            else
            {
                // C の `typedef struct vec3 {...} vec3;` は cppast 上 `using vec3
                // = vec3` として現れる。Cython では `cdef struct vec3` が既に名前
                // vec3 を定義済みなので、自己 typedef (右辺==別名) は再定義エラーに
                // なる。出力しない。
                std::string rhsForSelfCheck = !typeRhs.empty() ? typeRhs : typeVariantName;
                // In a namespace or class the right side is `fl::tri_type`.
                if(rhsForSelfCheck == pathOf(e)) rhsForSelfCheck = typeIdentifierName;
                if(typeAliasValue.empty() && typeAliasName.empty() &&
                   rhsForSelfCheck == typeIdentifierName && !typeIdentifierName.empty())
                {
                    // Self-typedef. For `typedef struct X {...} X;` the name X is
                    // already defined by `cdef struct X`, so emitting nothing is
                    // correct. But for an ANONYMOUS `typedef enum {...} X;` /
                    // `typedef struct {...} X;`, the body block is unnamed and X
                    // would be undefined — record X to be attached to that block
                    // in post-processing.
                    return indentSpace + "\x03" + typeIdentifierName + "\n";
                }

                // 通常の対応: `ctypedef <右辺型> <別名>`
                // typeRhs は `=` の後を順序通り(ポインタ/テンプレート/複数
                // キーワード対応)に連結したもの。これがあれば唯一の権威として
                // 使う(typeAliasName にも同じキーワードが入るため二重出力を避け
                // る)。無い場合のみ従来の typeAliasName/typeVariantName へ
                // フォールバックする。
                if(!typeRhs.empty())
                {
                    typeAliasDef += typeRhs;
                    typeAliasDef += " ";
                }
                else
                {
                    if(!typeAliasValue.empty())
                    {
                        typeAliasDef += typeAliasValue;
                        typeAliasDef += " ";
                    }
                    if(!typeAliasName.empty())
                    {
                        typeAliasDef += typeAliasName;
                        typeAliasDef += " ";
                    }
                    if(!typeVariantName.empty())
                    {
                        typeAliasDef += typeVariantName;
                        typeAliasDef += " ";
                    }
                }
                typeAliasDef += typeIdentifierName;
            }
            // インデントを保護しつつ宣言本体の空白を整形する
            // (callback typedef の `voidconst*` 等を修正)。
            typeAliasDef = normalizeDeclIndented(typeAliasDef);
            typeAliasDef += "\n";
            retStr = typeAliasDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::macro_definition_t)
        {
            std::cout << "macro_definition_t";
            std::cout << "\n";

            // 不要?
            /*
            std::string macroDefineDef   = "";
            std::string macroDefineName  = "";
            std::string macroDefineValue = "";

            macroDefineDef += indentSpace;

            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\n";

                IdentifierGenerator *sa = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sa != nullptr)
                {
                    macroDefineName = sa->GetString();
                }
                //IdentifierGenerator *sa = dynamic_cast<IdentifierGenerator*>(*itr);
                //if(sa != nullptr)
                //{
            }

            macroDefineDef += "DEF ";
            macroDefineDef += macroDefineName;
            macroDefineDef += macroDefineValue;
            macroDefineDef += "\n";
            retStr = macroDefineDef;
            */
        }
        else if(e.kind() == cppast::cpp_entity_kind::class_t)
        {
            std::cout << "class_t";
            std::cout << "\n";

            std::string classDef = "";
            std::string classKeyworkName = "";
            std::string className = "";

            classDef += indentSpace;

            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    if(sa->GetString() != "final") classKeyworkName = sa->GetString();
                }

                IdentifierGenerator *sb = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpClassName= sb->GetString();
                    if(!tmpClassName.empty())
                    {
                        className = tmpClassName;
                        // class_str = className;
                        classNameStack.push(className);
                        // メンバから ClassName:: を除去するために記録する。
                        if(std::find(currentClassNames.begin(), currentClassNames.end(), tmpClassName) == currentClassNames.end())
                            currentClassNames.push_back(tmpClassName);
                    }
                }

                PunctuationGenerator *sc = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sc != nullptr)
                {
                    std::string tmpPunctuation = sc->GetString();
                    if(tmpPunctuation == ";")
                    {
                        // 空定義として扱う
                        // className = tmpClassName;
                    }
                }
            }

            // second line
            // classDef += "cdef cppclass ";
            // classDef += "className";
            classDef += "cdef ";
            if(classKeyworkName == "class")
            {
                classDef += "cppclass";
                isClass = true;
            }
            else
            {
                classDef += classKeyworkName;
                isClass = false;
            }
            classDef += " ";
            classDef += className;
            classDef += ":";

            // ベースクラス継承する場合
            // (
            // Action
            // )

            classDef += "\n";

            // ファイル情報の付随
            // std::string headerRef = "\n";
            // headerRef += "cdef extern from \"" + base_filename + "\":" + "\n";
            // retStr += headerRef;

            retStr += classDef;
            isClassAccessPublic = false;
        }
        else if (e.kind() == cppast::cpp_entity_kind::class_template_t)
        {
            std::cout << "class_template_t";
            std::cout << "\n";
            
            classTemplateNames.clear();

            std::string classTemplateDef = "";
            std::string classTemplateKeyworkName = "";
            std::string classTemplateName = "";
            std::string classTemplateDefineName = "";

            classTemplateDef += indentSpace;

            bool isTemplate = false;
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    if(sa->GetString() == "final") continue;
                    classTemplateKeyworkName = sa->GetString();
                    // template
                    if(classTemplateKeyworkName == "template")
                    {
                        isTemplate = true;
                    }
                    // class
                }
                IdentifierGenerator *sb = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpClassName= sb->GetString();
                    if(isTemplate)
                    {
                        // Template 部分の対応
                        // TODO:複数定義しているケースの対応は?
                        classTemplateDefineName += tmpClassName;
                        classTemplateNames.push_back(tmpClassName);
                    }
                    else
                    {
                        if(!tmpClassName.empty())
                        {
                            classTemplateName = tmpClassName;
                            // メンバから ClassName:: を除去するために記録する。
                            if(std::find(currentClassNames.begin(), currentClassNames.end(), tmpClassName) == currentClassNames.end())
                                currentClassNames.push_back(tmpClassName);
                        }
                    }
                }
                PunctuationGenerator *sc = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sc != nullptr)
                {
                    std::string tmpPunctuation = sc->GetString();
                    if(tmpPunctuation == ";")
                    {
                        // 空定義として扱う
                        // classTemplateName = tmpClassName;
                        continue;
                    }

                    if(isTemplate)
                    {
                        // template parameter list: <T, N> -> [T, N]
                        if(tmpPunctuation == "<")
                        {
                            // start
                            classTemplateDefineName += "[";
                            continue;
                        }
                        if(tmpPunctuation == ",")
                        {
                            // 複数テンプレート引数の区切り
                            classTemplateDefineName += ", ";
                            continue;
                        }
                        if(tmpPunctuation == ">")
                        {
                            // end
                            classTemplateDefineName += "]";
                            isTemplate = false;
                            continue;
                        }
                    }
                }
            }

            // A parameter with a default is `T=*`, or `Box[]`-style uses that
            // leave it out do not compile.
            {
                std::string list;
                int index = 0;
                for(const auto& p : static_cast<const cppast::cpp_class_template&>(e).parameters())
                {
                    const bool hasDefault = hasDefaultArgument(p);
                    // `template <typename, typename = void>`
                    list += (list.empty() ? "" : ", ") +
                            (p.name().empty() ? "Unnamed" + std::to_string(index) : p.name()) +
                            (hasDefault ? "=*" : "");
                    ++index;
                }
                classTemplateDefineName = "[" + list + "]";
            }

            // first line
            // second line
            classTemplateDef += "cdef ";
            if(classTemplateKeyworkName == "class")
            {
                classTemplateDef += "cppclass";
                isClass = true;
            }
            else
            {
                classTemplateDef += classTemplateKeyworkName;
                isClass = false;
            }
            classTemplateDef += " ";
            classTemplateDef += classTemplateName;
            // template 引数: Name[T, N]
            classTemplateDef += classTemplateDefineName;
            // Cython のブロック開始
            classTemplateDef += ":";

            // ベースクラス継承する場合
            // (
            // Action
            // )
            classTemplateDef += "\n";
            
            // ファイル情報の付随
            // std::string headerRef = "\n";
            // headerRef += "cdef extern from \"" + base_filename + "\":" + "\n";
            // retStr += headerRef;

            retStr += classTemplateDef;
            isClassAccessPublic = false;
        }
        else if (e.kind() == cppast::cpp_entity_kind::access_specifier_t)
        {
            std::cout << "access_specifier_t";
            std::cout << "\n";

            std::string accessParam = "";
            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    accessParam = sa->GetString();
                    continue;
                }
            }

            // 権限が public 以外は、書き出さない。
            // case cppast::cpp_entity_kind::access_specifier_t:
            if(accessParam.compare("public") == 0)
            {
                std::cout << "isClassAccessPublic = true";
                isClassAccessPublic = true;
            }
            else
            {
                std::cout << "isClassAccessPublic = false";
                isClassAccessPublic = false;
            }
        }
        else if(e.kind() == cppast::cpp_entity_kind::constructor_t)
        {
            std::cout << "constructor_t";
            std::cout << "\n";

            // construct
            // Same gate as the member-function path: a STRUCT's members are
            // public by default and isClassAccessPublic only turns true on an
            // explicit access specifier, so the bare `!isClassAccessPublic`
            // silently dropped every struct constructor (and with it the
            // constructor-template skip/clear below, letting the captured
            // template params leak into the next member).
            if(!isClassAccessPublic && isClass)
            {
                // public 以外の項目は pxd に書き出さない。
                std::cout << "not public access constructor.";
                return "";
            }

            std::string constructorName = "";
            std::string constructorTemplateDef = "";
            constructorTemplateDef += indentSpace;

            bool isPunctuation = false;
            bool skipNextSpace = false;
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                // identifier と punctuation[;]を無視する
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    std::string tmpKeyword = sa->GetString();
                    // 接頭字
                    if(tmpKeyword == "static")
                    {
                        constructorName += "@staticmethod";
                        constructorName += "\n";
                        constructorName += indentSpace;
                        continue;
                    }
                    // `explicit` は Cython の .pxd では無効なので除去する。
                    // 直後の空白トークンも併せて捨てる。
                    if(tmpKeyword == "explicit")
                    {
                        skipNextSpace = true;
                        continue;
                    }

                    // 変数の戻り値定義
                    if(isPunctuation == false)
                    {
                        constructorName += tmpKeyword;
                    }
                    else
                    {
                        // 関数の呼び出し変数の型情報
                        if(tmpKeyword == "int")
                        {
                        }
                        else if(tmpKeyword == "float")
                        {
                        }
                        else if(tmpKeyword == "double")
                        {
                        }
                        constructorName += tmpKeyword;
                    }
                    continue;
                }

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpPunctuation = sb->GetString();
                    if(tmpPunctuation == "(")
                    {
                        isPunctuation = true;
                    }
                    else if(tmpPunctuation == ")")
                    {
                        isPunctuation = false;
                    }
                    else if(tmpPunctuation == ";")
                    {
                        continue;
                    }
                    // `<` / `>` flow through VERBATIM — same reasoning as the
                    // member-function path: the filtered rebuild dropped any
                    // template argument that was not one of the class's own
                    // template parameters (`Widget(std::shared_ptr<Res> r)`
                    // emitted `shared_ptr[]`); the whole-file #33 pass does
                    // the `<...>` -> `[...]` conversion.
                    constructorName += tmpPunctuation;
                    continue;
                }

                TokenGenerator *sd = dynamic_cast<TokenGenerator*>(*itr);
                if(sd != nullptr)
                {
                    std::string tmpToken = sd->GetString();
                    // 直前に除去した explicit に続く空白を捨てる。
                    if(skipNextSpace && tmpToken == " ")
                    {
                        skipNextSpace = false;
                        continue;
                    }
                    skipNextSpace = false;
                    constructorName += tmpToken;
                    continue;
                }
                
                constructorName += (*itr)->GetString();
            }

            // A constructor TEMPLATE is not declarable in Cython
            // (`Wrap[U](const U&)` is a syntax error — compiler-verified), so
            // skip it with a comment. This also consumes the proxy's captured
            // parameter names: leaving them pending made the NEXT plain
            // member emit a phantom template list (`int plain[U](int x)`),
            // and previously leaked into following free functions too.
            if(!pendingFunctionTemplateParams.empty())
            {
                pendingFunctionTemplateParams.clear();
                // normalize the DECL text only — running the spacing passes
                // over the whole comment rewrote the reason ("const ructor").
                constructorTemplateDef += "# skipped: " +
                    normalizeDeclSpacing(constructorName) +
                    "  (constructor template not declarable in Cython)\n";
                retStr = constructorTemplateDef;
                return retStr;
            }

            constructorTemplateDef += dropSignatureTail(constructorName);
            // インデントを保護しつつ宣言本体の空白を整形する。
            constructorTemplateDef = normalizeDeclIndented(constructorTemplateDef);
            constructorTemplateDef += "\n";
            retStr = constructorTemplateDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::destructor_t)
        {
            std::cout << "destructor_t";
            std::cout << "\n";

            // 基本対処しない?
            return "";

            if(!isClassAccessPublic)
            {
                // public 以外の項目は pxd に書き出さない。
                std::cout << "not public access destructor.";
                return "";
            }

            std::string destructorTemplateDef = "";
            destructorTemplateDef += indentSpace;

            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";
                destructorTemplateDef += (*itr)->GetString();
            }

            // public 以外での対応をどうするか?
            // 現状 : 書かない
            destructorTemplateDef += "\n";
            retStr = destructorTemplateDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::member_function_t)
        {
            std::cout << "member_function_t";
            std::cout << "\n";

            // union/struct のケースもある?ため、class であるかチェックする
            // TOOD: struct で function 呼び出しケースがあるか調査
            // if(!isClassAccessPublic)
            if(!isClassAccessPublic && isClass)
            {
                // public 以外の項目は pxd に書き出さない。
                std::cout << "not public access member_function.";
                return "";
            }

            // class 内の Function
            std::string classFunctionDef = "";
            std::string classFunctionName = "";
            std::string nsStr2 = "";

            if(false)
            {
                classFunctionDef += indentSpace;
                classFunctionDef += "@cython.wraparound(False)";
                classFunctionDef += "\n";
                classFunctionDef += indentSpace;
                classFunctionDef += "@cython.boundscheck(False)";
                classFunctionDef += "\n";
            }

            {
                // iterate a COPY: draining the real stack here broke the
                // namespace bookkeeping for every entity after the first.
                std::stack<std::string> nsCopy = namespaceStack;
                while(!nsCopy.empty())
                {
                    if(!nsStr2.empty()) nsStr2 += "::";
                    nsStr2 += nsCopy.top();
                    nsCopy.pop();
                }
            }
            classFunctionDef += indentSpace;

            // remove namespace?
            // myReplace(memberFuncDef, nsStr2, "");

            bool isPunctuation = false;
            bool skipNextSpace = false;
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";
                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    std::string tmpKeyword = sa->GetString();
                    // 接頭字
                    if(tmpKeyword == "static")
                    {
                        classFunctionName += "@staticmethod";
                        classFunctionName += "\n";
                        classFunctionName += indentSpace;
                        skipNextSpace = true;  // drop the space token after `static`
                        continue;
                    }
                    // `virtual` / `explicit` は Cython の cppclass では無効なので除去する。
                    // 直後の空白トークンも併せて捨てる(先頭に空白が残らないように)。
                    if(tmpKeyword == "virtual" || tmpKeyword == "explicit")
                    {
                        skipNextSpace = true;
                        continue;
                    }

                    // 変数の戻り値定義
                    if(isPunctuation == false)
                    {
                        /*
                        if(tmpKeyword == "int")
                        {
                            classFunctionName += "@cython.returns(cython.int)";
                            classFunctionName += "\n";
                        }
                        else if(tmpKeyword == "float")
                        {
                            classFunctionName += "@cython.returns(cython.float)";
                            classFunctionName += "\n";
                        }
                        else if(tmpKeyword == "double")
                        {
                            classFunctionName += "@cython.returns(cython.double)";
                            classFunctionName += "\n";
                        }
                        else if(tmpKeyword == "void")
                        {
                            classFunctionName += "@cython.returns(cython.double)";
                            classFunctionName += "\n";
                        }
                        else
                        {
                            // 定義しない。(不明なため)
                        }
                        */
                        // int

                        classFunctionName += tmpKeyword;
                        // classFunctionName += "cdef";
                    }
                    else
                    {
                        // 関数の呼び出し変数の型情報
                        if(tmpKeyword == "int")
                        {
                        }
                        else if(tmpKeyword == "float")
                        {
                        }
                        else if(tmpKeyword == "double")
                        {
                        }
                        classFunctionName += tmpKeyword;
                    }
                    continue;
                }

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpPunctuation = sb->GetString();
                    if(tmpPunctuation == "(")
                    {
                        // A member function TEMPLATE spells `Ret name[T, ...]
                        // (params)` in Cython, same as a free function
                        // template; the function_template_t proxy captured the
                        // parameter names, and this path never consumed them —
                        // PCLPointCloud2's `template<typename T> T& at(...)`
                        // emitted a bare, undefined `T`.
                        if(!isPunctuation && !pendingFunctionTemplateParams.empty())
                        {
                            classFunctionName += "[";
                            for(size_t pi = 0; pi < pendingFunctionTemplateParams.size(); ++pi)
                            {
                                if(pi) classFunctionName += ", ";
                                classFunctionName += pendingFunctionTemplateParams[pi];
                            }
                            classFunctionName += "]";
                        }
                        isPunctuation = true;
                    }
                    else if(tmpPunctuation == ")")
                    {
                        isPunctuation = false;
                    }
                    else if(tmpPunctuation == ";")
                    {
                        continue;
                    }
                    // `<` / `>` flow through VERBATIM. They used to open a
                    // filtered rebuild that kept only the class's own template
                    // parameter names, so a concrete argument vanished:
                    // `std::shared_ptr<Res> build()` emitted `shared_ptr[]`.
                    // The whole-file #33 pass already converts every
                    // identifier-adjacent `<...>` to `[...]` (nested args and
                    // `operator<` handled), so no rebuild is needed here.
                    classFunctionName += tmpPunctuation;
                    continue;
                }

                TokenGenerator *sd = dynamic_cast<TokenGenerator*>(*itr);
                if(sd != nullptr)
                {
                    std::string tmpToken = sd->GetString();
                    // 直前に除去した keyword(virtual/explicit)に続く空白を捨てる。
                    if(skipNextSpace && tmpToken == " ")
                    {
                        skipNextSpace = false;
                        continue;
                    }
                    skipNextSpace = false;
                    classFunctionName += tmpToken;
                    continue;
                }

                classFunctionName += (*itr)->GetString();
            }

            // 消費したテンプレート引数はクリアする（自由関数側と同じ規約）。
            pendingFunctionTemplateParams.clear();

            classFunctionName = dropSignatureTail(classFunctionName);
            if(emitNogil)
                classFunctionName += " nogil";
            // インデントを保護しつつ宣言本体の空白を整形する。
            classFunctionDef += normalizeDeclIndented(classFunctionName);
            classFunctionDef += "\n";
            retStr = classFunctionDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::enum_t)
        {
            std::cout << "enum_t";
            std::cout << "\n";

            std::string enumTemplateDef = "";
            std::string generatorParam = "";
            std::string enumTypeName = "";
            // #62: a scoped enum keeps its `class` — Cython 3 spells it
            // `enum class Kind:` and references the enumerators as
            // `Kind::X`; as a plain `enum` they would be emitted unscoped and
            // fail at C++ compile time.
            const bool scopedEnum = static_cast<const cppast::cpp_enum&>(e).is_scoped();

            enumTemplateDef += indentSpace;

            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                IdentifierGenerator *sa = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sa != nullptr)
                {
                    enumTypeName = sa->GetString();
                }
            }

            // `typedef enum { ... } Name;` — the enum entity is anonymous in the
            // token stream, but cppast still exposes the typedef name via
            // e.name(). Use it so the enum is a named, usable type in Cython
            // (otherwise references to `Name` are undefined). The matching
            // self-typedef (`Name = Name`) is dropped by the type_alias handler.
            if(enumTypeName.empty() && !e.name().empty())
            {
                enumTypeName = e.name();
            }

            // first line
            // second line

            if(isClass)
            {
                // class 内 enum 定義。Cython では cppclass 内のネスト enum は
                // `enum Name:` と書く(`cdef` は付けない — 付けると構文エラー)。
                // メンバは素の名前で列挙する。
                enumTemplateDef += scopedEnum ? "enum class" : "enum";
                if(!enumTypeName.empty())
                {
                    enumTemplateDef += " ";
                    enumTemplateDef += enumTypeName;
                }
                enumTemplateDef += ":";
                // enum の値出力を「素の名前」モードにする。
                isEnumClassInFlag = false;
            }
            else
            {
                // class 外定義
                enumTemplateDef += scopedEnum ? "cdef enum class" : "cdef enum";
                if(enumTypeName.empty())
                {
                    // None
                }
                else
                {
                    enumTemplateDef += " ";
                    // enumTemplateDef += "EnumTypeName";
                    enumTemplateDef += enumTypeName;
                }
                enumTemplateDef += ":";
                // enum in flag off?
                // Enum の値を設定する際の判断となるフラグを off にする?
                isEnumClassInFlag = false;
            }

            enumTemplateDef += "\n";

            // 先にファイル情報の付随
            // std::string headerRef = "\n";
            // headerRef += "cdef extern from \"" + base_filename + "\":" + "\n";
            // retStr += headerRef;

            retStr += enumTemplateDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::enum_value_t)
        {
            std::cout << "enum_value_t";
            std::cout << "\n";

            std::string enumValueDef = "";
            std::string enumValueName = "";
            std::string enumValue = "";
            std::string enumValueSign = "";
            bool isExpression = false;
            enumValueDef += indentSpace;

            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                IdentifierGenerator *sa = dynamic_cast<IdentifierGenerator*>(*itr);
                if(sa != nullptr)
                {
                    // FIRST identifier wins: it is the member name. A non-
                    // literal value expression can contain identifiers of its
                    // own (`BOOL = traits::asEnum_v<bool>` — the `bool` inside
                    // the template argument), and last-wins replaced the
                    // member name with them. Qualified pieces arrive as
                    // reference tokens, which is why only some members broke.
                    if(enumValueName.empty())
                        enumValueName = sa->GetString();
                    else
                        isExpression = true;
                    continue;
                }

                // Only a lone integer literal, signed or parenthesized, is a
                // value this can print. `1 << 3` used to come out as 3,
                // `6 - 1` as -1 and `~0` as 0; an enumerator without a value
                // is right, the C++ compiler knows it.
                PunctuationGenerator *sp = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sp != nullptr)
                {
                    const std::string punct = sp->GetString();
                    if((punct == "-" || punct == "+") && enumValue.empty() && enumValueSign.empty())
                        enumValueSign = punct;
                    else if(punct != "=" && punct != "(" && punct != ")" && punct != ",")
                        isExpression = true;
                    continue;
                }

                IntliteralGenerator *sb = dynamic_cast<IntliteralGenerator*>(*itr);
                if(sb != nullptr)
                {
                    if(!enumValue.empty()) isExpression = true;
                    enumValue = sb->GetString();
                    // C++14 digit separators and integer suffixes are not Cython.
                    enumValue.erase(std::remove(enumValue.begin(), enumValue.end(), '\''), enumValue.end());
                    while(!enumValue.empty() && std::strchr("uUlLzZ", enumValue.back()))
                        enumValue.pop_back();
                    continue;
                }

                if(dynamic_cast<CommentGenerator*>(*itr) == nullptr)
                    isExpression = true;
            }
            if(isExpression)
                enumValue.clear();
            else if(!enumValue.empty() && enumValueSign == "-")
                enumValue = enumValueSign + enumValue;

            if(isEnumClassInFlag)
            {
                // class 内 enum 定義
                // Enum 定義 + "_" + Enum 値名称
                enumValueDef += "EnumDef";
                enumValueDef += "_";
                // enumValueDef += "EnumValueName";
                enumValueDef += enumValueName;
                enumValueDef += " ";

                // 
                enumValueDef += "\"";
                // enumValueDef += ns_str;
                // enumValueDef += "::";
                {
                    // COPY for the same reason as the member-function path.
                    std::stack<std::string> nsCopy = namespaceStack;
                    bool first = true;
                    while(!nsCopy.empty())
                    {
                        if(!first) enumValueDef += "::";
                        first = false;
                        enumValueDef += nsCopy.top();
                        nsCopy.pop();
                    }
                }
                // enumValueDef += "ClassName";
                if(!classNameStack.empty())
                {
                    enumValueDef += classNameStack.top();
                    classNameStack.pop();
                    while(!classNameStack.empty())
                    {
                        enumValueDef += "::";
                        enumValueDef += classNameStack.top();
                        classNameStack.pop();
                    }
                }
                enumValueDef += "::";
                // enumTemplateValueDef += "EnumValueName";
                if(enumValueName.empty())
                {
                    // None
                    // error?
                }
                else
                {
                    // marks an enumerator called `pass`, see declareReservedNamesAndBases
                    if(enumValueName == "pass") enumValueDef += "\x02";
                    enumValueDef += enumValueName;
                }
            }
            else
            {
                // enum 単体定義
                // Cython enum member: `NAME` or `NAME = VALUE`.
                if(!enumValueName.empty())
                {
                    // marks an enumerator called `pass`, see declareReservedNamesAndBases
                    if(enumValueName == "pass") enumValueDef += "\x02";
                    enumValueDef += enumValueName;
                }

                // generatorLists -> intliteral
                if(!enumValue.empty())
                {
                    // 値が明示されている場合は `= 値` の形にする。
                    enumValueDef += " = ";
                    enumValueDef += enumValue;
                }
            }

            enumValueDef += "\n";
            retStr = enumValueDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::variable_t)
        {
            std::cout << "variable_t";
            std::cout << "\n";

            std::string variableDef = "";
            std::string variableBody = "";  // without indent; cleaned then indented

            // A namespace/global variable inside a `cdef extern from` block is
            // declared as `Type name` (no leading `extern`, no trailing `;` —
            // both are implicit/invalid in Cython). Drop the `extern`/`static`
            // storage keywords and the `;` punctuation; emit everything else.
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                KeywordGenerator* kw = dynamic_cast<KeywordGenerator*>(*itr);
                if(kw != nullptr)
                {
                    std::string k = kw->GetString();
                    if(k == "extern" || k == "static")
                        continue;  // storage class: drop
                    variableBody += k;
                    continue;
                }
                PunctuationGenerator* pn = dynamic_cast<PunctuationGenerator*>(*itr);
                if(pn != nullptr)
                {
                    if(pn->GetString() == ";")
                        continue;  // no trailing semicolons in a .pxd
                    variableBody += pn->GetString();
                    continue;
                }
                variableBody += (*itr)->GetString();
            }

            // east-const / spacing / namespace-qualifier 整形を通す。
            // 先頭にぶら下がった空白トークンは normalizeDeclSpacing が落とす。
            variableDef = indentSpace + stripNamespaceQualifiers(normalizeDeclSpacing(variableBody));
            variableDef += "\n";
            retStr = variableDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::member_variable_t)
        {
            std::cout << "member_variable_t";
            std::cout << "\n";

            // union/struct のケースでも呼び出されるため class 定義であるかチェックする
            // if(!isClassAccessPublic)
            if(!isClassAccessPublic && isClass)
            {
                // public 以外の項目は pxd に書き出さない。
                std::cout << "not public access member_variable.";
                return "";
            }

            std::string memberVariableDef = "";
            std::string memberVariableName = "";
            memberVariableName += indentSpace;
            // memberVariableName += indentBaseSpace;

            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                // IdentifierGenerator *sa = dynamic_cast<IdentifierGenerator*>(*itr);
                // if(sa != nullptr)
                // {
                //     memberVariableName = sa->GetString();
                // }

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpPunctuation = sb->GetString();
                    if(tmpPunctuation == ";")
                    {
                    }
                    else
                    {
                        memberVariableName += tmpPunctuation;
                    }
                    continue;
                }

                memberVariableName += (*itr)->GetString();
            }

            // 構造体/クラスメンバも east-const→west-const 等の整形を通す
            // (`unsigned char const* x` → `const unsigned char* x`)。
            if(memberVariableName.compare(indentSpace.size(), 8, "mutable ") == 0)
                memberVariableName.erase(indentSpace.size(), 8);
            memberVariableDef = normalizeDeclIndented(memberVariableName);
            memberVariableDef += "\n";
            retStr = memberVariableDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::bitfield_t)
        {
            std::cout << "bitfield_t";
            std::cout << "\n";

            if(!isClassAccessPublic && isClass)
            {
                std::cout << "not public access bitfield.";
                return "";
            }

            // Cython has no bit-field width syntax; emit the member as a plain
            // field and drop the `: <width>` part (everything from the ':' on).
            std::string bitfieldBody = "";
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string p = sb->GetString();
                    if(p == ":")
                        break;       // width follows — stop here
                    if(p == ";")
                        continue;
                    bitfieldBody += p;
                    continue;
                }
                bitfieldBody += (*itr)->GetString();
            }

            if(bitfieldBody.rfind("mutable ", 0) == 0) bitfieldBody.erase(0, 8);
            std::string bitfieldDef = indentSpace +
                stripNamespaceQualifiers(normalizeDeclSpacing(bitfieldBody));
            bitfieldDef += "\n";
            retStr = bitfieldDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::function_t)
        {
            std::cout << "function_t";
            std::cout << "\n";

            std::string functionDef = "";
            std::string functionName = "";
            
            // 先頭に定義する。
            if(false)
            {
                functionName += indentSpace;
                functionName += "@cython.wraparound(False)";
                functionName += "\n";
                functionName += indentSpace;
                functionName += "@cython.boundscheck(False)";
                functionName += "\n";
            }

            functionName += indentSpace;
            // functionName += indentBaseSpace;
            bool isPunctuation = false;
            bool fnSkipNextSpace = false;

            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";

                // 直前に挿入した @staticmethod 改行+インデントの後に来る空白
                // トークンを捨てる(行頭に余分な空白が残らないように)。
                {
                    TokenGenerator* _sp = dynamic_cast<TokenGenerator*>(*itr);
                    if(fnSkipNextSpace && _sp != nullptr && _sp->GetString() == " ")
                    {
                        fnSkipNextSpace = false;
                        continue;
                    }
                    fnSkipNextSpace = false;
                }

                KeywordGenerator *sa = dynamic_cast<KeywordGenerator*>(*itr);
                if(sa != nullptr)
                {
                    std::string tmpKeyword = sa->GetString();
                    // 接頭字
                    if(tmpKeyword == "static")
                    {
                        // At file level the word only means internal linkage.
                        if(isStaticMember(e))
                        {
                            functionName += "@staticmethod";
                            functionName += "\n";
                            functionName += indentSpace;
                        }
                        fnSkipNextSpace = true;  // drop the space token after `static`
                        continue;
                    }

                    // Inside a `cdef extern from` block a function is declared
                    // verbatim as `ReturnType name(params)` — there is no
                    // `cdef` prefix (that would be invalid Cython). Emit the
                    // keyword as-is, whether it is the return type (before '(')
                    // or a parameter type keyword (after '(').
                    functionName += tmpKeyword;
                    continue;
                }

                PunctuationGenerator *sb = dynamic_cast<PunctuationGenerator*>(*itr);
                if(sb != nullptr)
                {
                    std::string tmpPunctuation = sb->GetString();
                    if(tmpPunctuation == "(")
                    {
                        // 自由関数テンプレートは Cython では
                        // `Ret name[T, ...](params)` と書く。最初の '(' の直前で
                        // テンプレート引数リストを挿入する。
                        if(!isPunctuation && !pendingFunctionTemplateParams.empty())
                        {
                            functionName += "[";
                            for(size_t pi = 0; pi < pendingFunctionTemplateParams.size(); ++pi)
                            {
                                if(pi) functionName += ", ";
                                functionName += pendingFunctionTemplateParams[pi];
                            }
                            functionName += "]";
                        }
                        isPunctuation = true;
                    }
                    else if(tmpPunctuation == ")")
                    {
                        isPunctuation = false;
                    }
                    else if(tmpPunctuation == ";")
                    {
                        continue;
                    }
                    functionName += tmpPunctuation;
                    continue;
                }
                functionName += (*itr)->GetString();

                // IdentifierGenerator *sb = dynamic_cast<IdentifierGenerator*>(*itr);
                // if(sa != nullptr)
                // {
                //     functionName = sa->GetString();
                // }
            }
            // 消費したテンプレート引数はクリアする。
            pendingFunctionTemplateParams.clear();

            // 末尾に nogil をつける。(--no_nogil で抑止できる。)
            functionName = dropSignatureTail(functionName);
            if(emitNogil)
                functionName += " nogil";
            // インデントを保護しつつ宣言本体の空白を整形する。
            functionDef = normalizeDeclIndented(functionName);
            functionDef += "\n";
            retStr = functionDef;
        }
        else if(e.kind() == cppast::cpp_entity_kind::template_type_parameter_t)
        {
            std::cout << "template_type_parameter_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::non_type_template_parameter_t)
        {
            std::cout << "non_type_template_parameter_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::template_template_parameter_t)
        {
            std::cout << "template_template_parameter_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::alias_template_t)
        {
            std::cout << "alias_template_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::variable_template_t)
        {
            std::cout << "variable_template_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::function_template_t)
        {
            std::cout << "function_template_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::function_template_specialization_t)
        {
            std::cout << "function_template_specialization_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::static_assert_t)
        {
            std::cout << "static_assert_t";
            std::cout << "\n";
        }
        else if(e.kind() == cppast::cpp_entity_kind::unexposed_t)
        {
            std::cout << "unexposed_t";
            std::cout << "\n";
        }
        else
        {
            // cpp_entity_kind.hpp
            std::cout << "Unknown Param";
            std::cout << "\n";
            std::cout << (int)e.kind();
            std::cout << "\n";

            std::string otherDef = "";

            // class 外定義
            // generatorLists -> Identifier
            // lineGeneratorStack Iterator
            for(auto itr = generatorLists.begin(); itr != generatorLists.end(); ++itr)
            {
                std::cout << (*itr)->GetType();
                std::cout << " \"";
                std::cout << (*itr)->GetString();
                std::cout << "\"\n";
            }
            otherDef += "\n";

            retStr = otherDef;
        }

        return retStr;
    }

    // doxygen のコメント記述に関しての有無をチェックする.
    // TODO: コメント内容の取得はどうやって行うか?
    bool isDocumented(IDocRoot *brief, IDocRoot *detailed, IDocRoot *inbody = nullptr)
    {
        bool found = false;

        // brief
        if (brief)
        {
            IDocIterator *docIt = brief->contents();
            if (docIt == nullptr)
            {
                return false;
            }

            // IDocInternal *docIntern = brief->internal();
            // if (docIntern == nullptr)
            // {
            //  return false;
            // }
            // printf("docIntern->paragraphs enter.\n");
            // IDocIterator *docIterPara = docIntern->paragraphs();
            // printf("docIntern->paragraphs exit.\n");
            // if (docIterPara == nullptr)
            // {
            //  return false;
            // }

            // printf("docIntern->subSections enter.\n");
            // IDocIterator *docIterSubSections = docIntern->subSections();
            // printf("docIntern->subSections exit.\n");
            // if (docIterSubSections == nullptr)
            // {
            //  return false;
            // }
            IDoc* docCur = nullptr;
            // docCur = docIterPara->current();
            // docCur = docIterSubSections->current();
            // if(docCur == nullptr)
            // {
            //  printf("docCur is null.\n");
            //  return false;
            // }

            IDocPara* docPara = nullptr;
            IDocIterator *docIter2 = nullptr;
            IDocIterator *docIter3 = nullptr;
            IDoc* docParaCur = nullptr;

            for (docIt->toFirst(); (docCur = docIt->current()); docIt->toNext())
            // for (docIterPara->toFirst(); (docCur = docIterPara->current()); docIterPara->toNext())
            // for (docIterSubSections->toFirst(); (docCur = docIterSubSections->current()); docIterSubSections->toNext())
            {
                if (docCur) // method has brief description
                {
                    printf("doc(brief) : kind = %d.\n", docCur->kind());
                    switch (docCur->kind())
                    {
                        case IDoc::Para:
                            printf("docPara convert enter.\n");
                            docPara = static_cast<IDocPara*>(docCur);
                            if(docPara == nullptr) 
                            {
                                printf("docPara is null.\n");
                                continue;
                            }
                            printf("docPara->kind() = %d.\n", docPara->kind());
                    	    // printf("docPara->text() = %d.\n", docPara->text()->isEmpty());
                            // printf("docPara->text() = %s.\n", docPara->text().data());
                            printf("docPara convert exit.\n");

                            // // TODO: 変換NG(contents が存在しないため)
                            printf("docIter2 contents enter.\n");
                    	    // ParagraphHandle の情報?
                            docIter2 = docPara->contents();
                            if(docIter2 == nullptr) 
                            {
                                printf("docIter2 is null.\n");
                                continue;
                            }
                            printf("docIter2 contents exit.\n");
                            // 
                            // printf("docIter3 contents enter.\n");
                            // docParaCur = docIter2->current();
                    	    // // docIter3 = docParaCur->contents();
                            // // if(docIter3 == nullptr) 
                            // // {
                            // //     continue;
                            // //     printf("docIter3 is null.\n");
                            // // }
                            // // printf("docIter3 contents exit.\n");
                            // // 
                            // // for (docIter3->toFirst(); (docParaCur = docIter3->current()); docIter3->toNext())
                            // // {
                            // //     printf("enter.\n");
                            // //     if(docParaCur != nullptr)
                            // //     {
                            // //         printf("Doc(Para): kind = %d.\n", docParaCur->kind());
                            // //     }
                            // //     printf("exit.\n");
                            // // }
                            break;

                        case IDoc::Text:
                        case IDoc::MarkupModifier:     //  3 -> IDocMarkupModifier
                        case IDoc::ItemizedList:       //  4 -> IDocItemizedList
                        case IDoc::OrderedList:        //  5 -> IDocOrderedList
                        case IDoc::ListItem:           //  6 -> IDocListItem
                        case IDoc::ParameterList:      //  7 -> IDocParameterList
                        case IDoc::Parameter:          //  8 -> IDocParameter
                        case IDoc::SimpleSect:         //  9 -> IDocSimpleSect
                        case IDoc::Title:              // 10 -> IDocTitle
                        case IDoc::Ref:                // 11 -> IDocRef
                        case IDoc::VariableList:       // 12 -> IDocVariableList
                        case IDoc::VariableListEntry:  // 13 -> IDocVariableListEntry
                        case IDoc::HRuler:             // 14 -> IDocHRuler
                        case IDoc::LineBreak:          // 15 -> IDocLineBreak
                        case IDoc::ULink:              // 16 -> IDocULink
                        case IDoc::EMail:              // 17 -> IDocEMail
                        case IDoc::Link:               // 18 -> IDocLink
                        case IDoc::ProgramListing:     // 19 -> IDocProgramListing
                        case IDoc::CodeLine:           // 20 -> IDocCodeLine
                        case IDoc::Highlight:          // 21 -> IDocHighlight
                        case IDoc::Formula:            // 22 -> IDocFormula
                        case IDoc::Image:              // 23 -> IDocImage
                        case IDoc::DotFile:            // 24 -> IDocDotFile
                        case IDoc::IndexEntry:         // 25 -> IDocIndexEntry
                        case IDoc::Table:              // 26 -> IDocTable
                        case IDoc::Row:                // 27 -> IDocRow
                        case IDoc::Entry:              // 28 -> IDocEntry
                        case IDoc::Section:            // 29 -> IDocSection
                        case IDoc::Verbatim:           // 30 -> IDocVerbatim
                        case IDoc::Copy:               // 31 -> IDocCopy
                        case IDoc::TocList:            // 32 -> IDocTocList
                        case IDoc::TocItem:            // 33 -> IDocTocItem
                        case IDoc::Anchor:             // 34 -> IDocAnchor
                        case IDoc::Symbol:             // 35 -> IDocSymbol
                        case IDoc::Internal:           // 36 -> IDocInternal
                        case IDoc::Root:               // 37 -> IDocRoot
                        case IDoc::ParameterItem:      // 38 -> IDocParameterItem
                            break;

                        default: break;
                    }

                	found=true;
                }
            }
            docIt->release();
        }

        // detail
        if (detailed)
        {
            IDocIterator *docIt = detailed->contents();
            IDoc* docCur = nullptr;
            IDocPara* docPara = nullptr;
            IDocIterator *docIter2 = nullptr;
            IDocIterator *docIter3 = nullptr;
            IDoc* docParaCur = nullptr;

            for (docIt->toFirst(); (docCur = docIt->current()); docIt->toNext())
            {
                if (docCur) // method has brief description
                {
                	printf("doc(detailed) : kind = %d.\n", docCur->kind());
                	// detailed の場合は、contents が存在するケースがある?
            		switch (docCur->kind())
                    {
                        case IDoc::Para:
                            printf("docPara convert enter.\n");
                            docPara = static_cast<IDocPara*>(docCur);
                            if(docPara == nullptr) 
                            {
                                printf("docPara is null.\n");
                                continue;
                            }
                            printf("docPara->kind() = %d.\n", docPara->kind());
                    	    // if(docPara->text() == nullptr) 
                    		// { 
                    		// 	printf("docPara->text() is null.\n");
                    		// 	continue; 
                    		// }
                    	    // printf("docPara->text() = %d.\n", docPara->text()->isEmpty());
                            // printf("docPara->text() = %s.\n", docPara->text()->latin1());
                            printf("docPara convert exit.\n");

                            //// TODO: 変換NG(contents が存在しないため)
                            //printf("docIter2 contents enter.\n");
                            //docIter2 = docPara->contents();
                            //if(docIter2 == nullptr) 
                            //{
                            //    printf("docIter2 is null.\n");
                            //    continue;
                            //}
                            //printf("docIter2 contents exit.\n");
                            //
                            //printf("docIter3 contents enter.\n");
                            //docParaCur = docIter2->current();
                            //docIter3 = docParaCur->contents();
                            //if(docIter3 == nullptr) 
                            //{
                            //    continue;
                            //    printf("docIter3 is null.\n");
                            //}
                            //printf("docIter3 contents exit.\n");
                            //
                            //for (docIter3->toFirst(); (docParaCur = docIter3->current()); docIter3->toNext())
                            //{
                            //    printf("enter.\n");
                            //    if(docParaCur != nullptr)
                            //    {
                            //        printf("Doc(Para): kind = %d.\n", docParaCur->kind());
                            //    }
                            //    printf("exit.\n");
                            //}
                            break;

                        case IDoc::Text:
                        case IDoc::MarkupModifier:     //  3 -> IDocMarkupModifier
                        case IDoc::ItemizedList:       //  4 -> IDocItemizedList
                        case IDoc::OrderedList:        //  5 -> IDocOrderedList
                        case IDoc::ListItem:           //  6 -> IDocListItem
                        case IDoc::ParameterList:      //  7 -> IDocParameterList
                        case IDoc::Parameter:          //  8 -> IDocParameter
                        case IDoc::SimpleSect:         //  9 -> IDocSimpleSect
                        case IDoc::Title:              // 10 -> IDocTitle
                        case IDoc::Ref:                // 11 -> IDocRef
                        case IDoc::VariableList:       // 12 -> IDocVariableList
                        case IDoc::VariableListEntry:  // 13 -> IDocVariableListEntry
                        case IDoc::HRuler:             // 14 -> IDocHRuler
                        case IDoc::LineBreak:          // 15 -> IDocLineBreak
                        case IDoc::ULink:              // 16 -> IDocULink
                        case IDoc::EMail:              // 17 -> IDocEMail
                        case IDoc::Link:               // 18 -> IDocLink
                        case IDoc::ProgramListing:     // 19 -> IDocProgramListing
                        case IDoc::CodeLine:           // 20 -> IDocCodeLine
                        case IDoc::Highlight:          // 21 -> IDocHighlight
                        case IDoc::Formula:            // 22 -> IDocFormula
                        case IDoc::Image:              // 23 -> IDocImage
                        case IDoc::DotFile:            // 24 -> IDocDotFile
                        case IDoc::IndexEntry:         // 25 -> IDocIndexEntry
                        case IDoc::Table:              // 26 -> IDocTable
                        case IDoc::Row:                // 27 -> IDocRow
                        case IDoc::Entry:              // 28 -> IDocEntry
                        case IDoc::Section:            // 29 -> IDocSection
                        case IDoc::Verbatim:           // 30 -> IDocVerbatim
                        case IDoc::Copy:               // 31 -> IDocCopy
                        case IDoc::TocList:            // 32 -> IDocTocList
                        case IDoc::TocItem:            // 33 -> IDocTocItem
                        case IDoc::Anchor:             // 34 -> IDocAnchor
                        case IDoc::Symbol:             // 35 -> IDocSymbol
                        case IDoc::Internal:           // 36 -> IDocInternal
                        case IDoc::Root:               // 37 -> IDocRoot
                        case IDoc::ParameterItem:      // 38 -> IDocParameterItem
                            break;

                        default: break;
                    }

                	found = true;
                }
            }
            docIt->release();
        }
        return found;
    }

    /*
    Compound compoundById(std::string id)
    {
        return Compound::Create (doxygen->compoundById(id));
    }

    Compound compoundByName(std::string name)
    {
        return Compound::Create (doxygen->compoundById(name));
    }

    Compound memberById(std::string id)
    {
        return Compound::Create (doxygen->compoundById(id));
    }

    Compound memberByName(std::string name)
    {
        return Compound::Create (doxygen->compoundById(name));
    }
    */
    void printDoxygen(IDoxygen* doxygen)
    {
        int numClasses=0;
        int numDocClasses=0;
        int numStructs=0;
        int numUnions=0;
        int numInterfaces=0;
        int numExceptions=0;
        int numNamespaces=0;
        int numFiles=0;
        int numGroups=0;
        int numPages=0;
        int numPackages=0;
        int numPubMethods=0;
        int numProMethods=0;
        int numPriMethods=0;
        int numDocPubMethods=0;
        int numDocProMethods=0;
        int numDocPriMethods=0;
        int numFunctions=0;
        int numAttributes=0;
        int numVariables=0;
        int numDocFunctions=0;
        int numDocAttributes=0;
        int numDocVariables=0;
        int numParams=0;

        // index.xml の解析
        // compound の取得
        ICompoundIterator *cli = doxygen->compounds();
        ICompound *comp;
        for (cli->toFirst(); (comp = cli->current()); cli->toNext())
        {
            // パターンが複数ある?
            // compound タグ/name
            // memberdef タグ/name?
            printf("Processing %s\n", comp->name()->latin1());
            printf("ID %s\n" , comp->id()->latin1());
            // CompoundKind
            // printf("CompoundKind %d\n" , comp->kind());
            printf("CompoundKind %s\n" , comp->kindString()->latin1());
            bool hasDocs = isDocumented(comp->briefDescription(), comp->detailedDescription());
            switch (comp->kind())
            {
                case ICompound::Class:
                    numClasses++;
                    if (hasDocs)
                    {
                        numDocClasses++;
                    }
                    break;
                case ICompound::Struct:     numStructs++;    break;
                case ICompound::Union:      numUnions++;     break;
                case ICompound::Interface:  numInterfaces++; break;
                case ICompound::Exception:  numExceptions++; break;
                case ICompound::Namespace:  numNamespaces++; break;
                case ICompound::File:       numFiles++;      break;
                case ICompound::Group:      numGroups++;     break;
                case ICompound::Page:       numPages++;      break;
                default: break;
            }

            // compound の下層タグの取得
            ISectionIterator *sli = comp->sections();
            ISection *sec;
            for (sli->toFirst(); (sec = sli->current()); sli->toNext())
            {
                // member タグの取得
                IMemberIterator *mli = sec->members();
                IMember *mem;
                for (mli->toFirst(); (mem=mli->current()); mli->toNext())
                {
                    // MemberKind
                    printf("    (Member)%s\n", mem->name()->latin1());
                    printf("    (Member)ID %s\n" , mem->id()->latin1());
                    // printf("MemberKind %d\n" , mem->kind());
                    printf("    (Member)Kind %s\n" , mem->kindString()->latin1());
                    printf("    (Member)Protection %s\n" , mem->protection()->latin1());

                    IParamIterator *pli = mem->parameters();
                    IParam *par;
                    if (comp->kind()==ICompound::Class || 
                        comp->kind()==ICompound::Struct || 
                        comp->kind()==ICompound::Interface)
                    {
                        if (mem->kind()==IMember::Function ||
                            mem->kind()==IMember::Prototype ||
                            mem->kind()==IMember::Signal ||
                            mem->kind()==IMember::Slot ||
                            mem->kind()==IMember::DCOP) // is a "method"
                        {
                            // pxd で対処する項目は public のみ
                            if (mem->section()->isPublic())
                            {
                                numPubMethods++;
                                if (isDocumented(mem->briefDescription(), mem->detailedDescription(), mem->inbodyDescription()))
                                {
                                    numDocPubMethods++;
                                }
                            }
                            else if (mem->section()->isProtected())
                            {
                                numProMethods++;
                                if (isDocumented(mem->briefDescription(), mem->detailedDescription()))
                                {
                                    numDocProMethods++;
                                }
                            }
                            else if (mem->section()->isPrivate())
                            {
                                numPriMethods++;
                                if (isDocumented(mem->briefDescription(), mem->detailedDescription()))
                                {
                                    numDocPriMethods++;
                                }
                            }
                        }
                        else if (mem->kind()==IMember::Variable || 
                                 mem->kind()==IMember::Property) // is an "attribute"
                        {
                            numAttributes++;
                            if (isDocumented(mem->briefDescription(), mem->detailedDescription()))
                            {
                                numDocAttributes++;
                            }
                        }
                    }
                    else if (comp->kind()==ICompound::File ||
                             comp->kind()==ICompound::Namespace
                            )
                    {
                        if (mem->kind()==IMember::Function ||
                            mem->kind()==IMember::Prototype ||
                            mem->kind()==IMember::Signal ||
                            mem->kind()==IMember::Slot ||
                            mem->kind()==IMember::DCOP
                            ) // is a "method"
                        {
                            numFunctions++;
                            if (isDocumented(mem->briefDescription(), mem->detailedDescription()))
                            {
                                numDocFunctions++;
                            }
                        }
                        else if (mem->kind()==IMember::Variable || 
                                 mem->kind()==IMember::Property
                                ) // is an "attribute"
                        {
                            numVariables++;
                            if (isDocumented(mem->briefDescription(),mem->detailedDescription()))
                            {
                                numDocVariables++;
                            }
                        }
                    }
               
                    for (pli->toFirst();(par=pli->current());pli->toNext())
                    {
                        numParams++;
                    }
                    const char *type = mem->typeString()->latin1();
                    if (type && strcmp(type, "void"))
                    {
                        numParams++; // count non-void return types as well
                    }
                    pli->release();
                }
                mli->release();
            }
            sli->release();

            comp->release();
        }
        cli->release();

        int numMethods    = numPubMethods+numProMethods+numPriMethods;
        int numDocMethods = numDocPubMethods+numDocProMethods+numDocPriMethods;

        printf("Metrics:\n");
        printf("-----------------------------------\n");
        if (numClasses>0)    printf("Classes:     %10d (%d documented)\n",numClasses, numDocClasses);
        if (numStructs>0)    printf("Structs:     %10d\n",numStructs);
        if (numUnions>0)     printf("Unions:      %10d\n",numUnions);
        if (numInterfaces>0) printf("Interfaces:  %10d\n",numInterfaces);
        if (numExceptions>0) printf("Exceptions:  %10d\n",numExceptions);
        if (numNamespaces>0) printf("Namespaces:  %10d\n",numNamespaces);
        if (numFiles>0)      printf("Files:       %10d\n",numFiles);
        if (numGroups>0)     printf("Groups:      %10d\n",numGroups);
        if (numPages>0)      printf("Pages:       %10d\n",numPages);
        if (numPackages>0)   printf("Packages:    %10d\n",numPackages);
        if (numMethods>0)    printf("Methods:     %10d (%d documented)\n",numMethods,numDocMethods);
        if (numPubMethods>0) printf("  Public:    %10d (%d documented)\n",numPubMethods,numDocPubMethods);
        if (numProMethods>0) printf("  Protected: %10d (%d documented)\n",numProMethods,numDocProMethods);
        if (numPriMethods>0) printf("  Private:   %10d (%d documented)\n",numPriMethods,numDocPriMethods);
        if (numFunctions>0)  printf("Functions:   %10d (%d documented)\n",numFunctions,numDocFunctions);
        if (numAttributes>0) printf("Attributes:  %10d (%d documented)\n",numAttributes,numDocAttributes);
        if (numVariables>0)  printf("Variables:   %10d (%d documented)\n",numVariables,numDocVariables);
        if (numParams>0)     printf("Params:      %10d\n",numParams);
        printf("-----------------------------------\n");
        if (numClasses>0)    printf("Avg. #methods/compound:  %10f\n",(double)numMethods/(double)numClasses);
        if (numMethods>0)    printf("Avg. #params/method:     %10f\n",(double)numParams/(double)numMethods);
        printf("-----------------------------------\n");
    }
};

// TODO: 対象モジュールのインクルードパスを取得
// # BUILTIN_HEADERS_DIR = os.path.join(os.path.dirname(__file__), 'include')
// # Types declared by pycparser fake headers that we should ignore
