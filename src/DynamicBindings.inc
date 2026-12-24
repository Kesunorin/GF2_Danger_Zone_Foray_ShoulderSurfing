// Included inside namespace runtime. All metadata work happens during binding;
// member resolutions are cached before gameplay callbacks begin.
inline const char *Api::checkedText(const char *p) {
    if (!p)
        throw std::runtime_error("Null runtime metadata text");
    size_t scanned{};
    while (scanned < 1024) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(p + scanned, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            info.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            break;
        auto available = reinterpret_cast<const char *>(info.BaseAddress) + info.RegionSize - (p + scanned);
        auto count = std::min(size_t(available), 1024 - scanned);
        if (memchr(p + scanned, 0, count))
            return p;
        scanned += count;
    }
    throw std::runtime_error("Runtime metadata text bound exceeded");
}
inline std::string Api::fullName(Class c) {
    if (!c)
        return "";
    std::string ns = checkedText(classNamespace(c)), name = checkedText(className(c));
    return ns.empty() ? name : ns + "." + name;
}
inline const BindingClass *Api::descriptor(const std::string &name, const char *image) {
    const BindingClass *found{};
    for (size_t i = 0; i < catalogCount; ++i) {
        const auto &candidate = catalog[i];
        if (name != candidate.name || (image && strcmp(image, candidate.image)))
            continue;
        if (found)
            return nullptr;
        found = &candidate;
    }
    return found;
}
inline const BindingClass *Api::descriptor(Class c) {
    auto it = classSpecs.find(c);
    if (it != classSpecs.end())
        return it->second;
    auto spec = descriptor(fullName(c));
    if (spec)
        classSpecs[c] = spec;
    return spec;
}
inline std::string Api::shape(Class c) {
    std::vector<std::string> rows;
    auto parent = classParent(c);
    rows.push_back("P:" + (parent ? coarseBinding(fullName(parent)) : ""));
    void *iter{};
    unsigned count{};
    while (auto f = fields(c, &iter)) {
        if (++count > 512)
            throw std::runtime_error("Binding field enumeration bound");
        rows.push_back("F:" + coarseBinding(checkedText(typeName(fieldType(f)))) + ":" +
                       (fieldFlags(f) & 16 ? "true:" : "false:") + stableBinding(checkedText(fieldName(f))));
    }
    iter = nullptr;
    count = 0;
    while (auto m = methods(c, &iter)) {
        if (++count > 2048)
            throw std::runtime_error("Binding method enumeration bound");
        auto argc = methodParamCount(m);
        if (argc > 64)
            throw std::runtime_error("Binding parameter enumeration bound");
        std::string type = checkedText(typeName(methodResult(m)));
        type += "(";
        for (unsigned i = 0; i < argc; ++i) {
            if (i)
                type += "|";
            type += checkedText(typeName(methodParam(m, i)));
        }
        type += ")";
        rows.push_back("M:" + coarseBinding(type) + ":" + stableBinding(checkedText(methodName(m))));
    }
    return joinBindingShape(std::move(rows));
}
inline const MigrationType *Api::migrationType(const std::string &name, bool target) {
    const MigrationType *found{};
    for (size_t i{}; i < typeMigrationCount; ++i) {
        const auto &entry = typeMigrations[i];
        if (name != (target ? entry.target : entry.name))
            continue;
        if (found && strcmp(found->name, entry.name))
            throw std::runtime_error("Ambiguous migration type: " + name);
        found = &entry;
    }
    return found;
}
inline bool Api::migrationValid(Class c) {
    if (!c)
        return false;
    auto cached = migrationValidated.find(c);
    if (cached != migrationValidated.end())
        return cached->second;
    auto assigned = classMigrations.find(c);
    auto spec = assigned == classMigrations.end() ? migrationType(fullName(c), true) : assigned->second;
    bool valid = spec && additiveBindingShape(spec->shape, shape(c));
    migrationValidated[c] = valid;
    return valid;
}
inline const MigrationField *Api::migrationField(Class c, const char *name) {
    if (!migrationValid(c))
        return nullptr;
    auto assigned = classMigrations.find(c);
    auto owner = assigned == classMigrations.end() ? migrationType(fullName(c), true) : assigned->second;
    for (size_t i{}; i < fieldMigrationCount; ++i) {
        const auto &entry = fieldMigrations[i];
        if (!strcmp(entry.owner, owner->name) && !strcmp(entry.name, name))
            return &entry;
    }
    return nullptr;
}
inline const MigrationMethod *Api::migrationMethod(Class c, const char *name, int argc) {
    if (!migrationValid(c))
        return nullptr;
    auto assigned = classMigrations.find(c);
    auto owner = assigned == classMigrations.end() ? migrationType(fullName(c), true) : assigned->second;
    const MigrationMethod *found{};
    for (size_t i{}; i < methodMigrationCount; ++i) {
        const auto &entry = methodMigrations[i];
        if (!strcmp(entry.owner, owner->name) && !strcmp(entry.name, name) &&
            int(bindingParameters(entry.params).size()) == argc) {
            if (found)
                throw std::runtime_error(std::string("Ambiguous migration overload: ") + name);
            found = &entry;
        }
    }
    return found;
}
inline bool Api::namedClass(Class c, const char *expected) {
    if (!c)
        return false;
    if (!strcmp(className(c), expected) || fullName(c) == expected)
        return true;
    auto migration = migrationType(expected);
    if (!migration)
        migration = migrationType(expected, true);
    if (!migration)
        return false;
    std::string logical = migration->name;
    auto dot = logical.rfind('.');
    return c == find(migration->image, dot == std::string::npos ? "" : logical.substr(0, dot).c_str(),
                     dot == std::string::npos ? logical.c_str() : logical.substr(dot + 1).c_str());
}
inline Field Api::uniqueReferenceField(Class c, Class type, bool isStatic) {
    Field found{};
    if (!type || isValueType(type))
        throw std::runtime_error("Reference field requires a reference type");
    for (unsigned depth{}; c && depth < 8; ++depth, c = classParent(c)) {
        void *iterator{};
        unsigned count{};
        while (auto f = fields(c, &iterator)) {
            if (++count > 512)
                throw std::runtime_error("Typed reference field enumeration bound");
            if (bool(fieldFlags(f) & 16) != isStatic || classFromType(fieldType(f)) != type)
                continue;
            if (found)
                throw std::runtime_error("Ambiguous typed reference field");
            found = f;
        }
    }
    if (!found)
        throw std::runtime_error("Typed reference field unavailable");
    return found;
}
inline Class Api::find(const char *imageNameRequested, const char *ns, const char *name) {
    std::string requested = *ns ? std::string(ns) + "." + name : name;
    std::string key = std::string(imageNameRequested) + ":" + requested;
    auto it = classAliases.find(key);
    if (it != classAliases.end())
        return it->second;
    auto image = findImage(imageNameRequested);
    auto found = classFromName(image, ns, name);
    auto spec = bindingsEnabled ? descriptor(requested, imageNameRequested) : nullptr;
    auto migrationSpec = bindingsEnabled ? migrationType(requested) : nullptr;
    if (!migrationSpec && bindingsEnabled)
        migrationSpec = migrationType(requested, true);
    if (migrationSpec && strcmp(migrationSpec->image, imageNameRequested))
        migrationSpec = nullptr;
    if (!found && bindingsEnabled) {
        auto migration = migrationSpec;
        if (migration && !strcmp(migration->image, imageNameRequested)) {
            std::string target = migration->target;
            auto dot = target.rfind('.');
            auto candidate = classFromName(image, dot == std::string::npos ? "" : target.substr(0, dot).c_str(),
                                          dot == std::string::npos ? target.c_str() : target.substr(dot + 1).c_str());
            if (!candidate) {
                auto count = imageClassCount(image);
                if (count > 100000)
                    throw std::runtime_error("Migration class enumeration bound");
                for (unsigned i = 0; i < count; ++i) {
                    auto item = imageClass(image, i);
                    if (!item || fullName(item) != target)
                        continue;
                    if (candidate)
                        throw std::runtime_error("Ambiguous nested migration type: " + requested);
                    candidate = item;
                }
            }
            if (candidate && migrationValid(candidate)) {
                found = candidate;
                ++resolvedClasses;
            }
        }
    }
    if (!found && !spec && !migrationSpec) {
        auto count = imageClassCount(image);
        if (count > 100000)
            throw std::runtime_error("Named nested class enumeration bound");
        for (unsigned i = 0; i < count; ++i) {
            auto item = imageClass(image, i);
            if (!item || fullName(item) != requested)
                continue;
            if (found)
                throw std::runtime_error("Ambiguous named nested type: " + requested);
            found = item;
        }
    }
    if (!found && migrationSpec && externalProfile)
        throw std::runtime_error("External binding type changed: " + requested);
    if (!found && (spec || migrationSpec)) {
        // The most recent semantic migration is also a structural catalog.
        // Its target spelling may change again; do not fall back to the much
        // older catalog merely because that spelling disappeared.
        const std::string expectedShape = migrationSpec ? migrationSpec->shape : spec->shape;
        unsigned expectedFields{}, expectedMethods{};
        size_t rowStart{};
        while (rowStart < expectedShape.size()) {
            if (expectedShape.compare(rowStart, 2, "F:") == 0)
                ++expectedFields;
            if (expectedShape.compare(rowStart, 2, "M:") == 0)
                ++expectedMethods;
            auto next = expectedShape.find('\n', rowStart);
            if (next == std::string::npos)
                break;
            rowStart = next + 1;
        }
        auto index = shapeIndexes.find(image);
        if (index == shapeIndexes.end()) {
            std::unordered_map<std::string, std::vector<Class>> candidates;
            auto count = imageClassCount(image);
            if (count > 100000)
                throw std::runtime_error("Binding image class bound");
            // Index only counts first. Build full type-name shapes lazily for a
            // matching bucket, avoiding whole-game signature string allocation.
            for (unsigned i = 0; i < count; ++i) {
                auto candidate = imageClass(image, i);
                if (!candidate)
                    continue;
                void *iter{};
                unsigned fieldCount{}, methodCount{};
                while (fields(candidate, &iter) && fieldCount <= 512)
                    ++fieldCount;
                if (fieldCount > 512)
                    continue;
                iter = nullptr;
                while (methods(candidate, &iter) && methodCount <= 2048)
                    ++methodCount;
                if (methodCount > 2048)
                    continue;
                candidates[std::to_string(fieldCount) + ":" + std::to_string(methodCount)].push_back(
                    candidate);
            }
            index = shapeIndexes.emplace(image, std::move(candidates)).first;
        }
        for (const auto &bucket : index->second) {
            auto separator = bucket.first.find(':');
            auto fieldCount = std::stoul(bucket.first.substr(0, separator));
            auto methodCount = std::stoul(bucket.first.substr(separator + 1));
            if (fieldCount < expectedFields || methodCount < expectedMethods ||
                (fieldCount + methodCount + 1) * 100 > (expectedFields + expectedMethods + 1) * 112)
                continue;
            for (auto candidate : bucket.second) {
                auto liveShape = classShapes.find(candidate);
                if (liveShape == classShapes.end()) {
                    try {
                        liveShape = classShapes.emplace(candidate, shape(candidate)).first;
                    } catch (const std::exception &) {
                        continue;
                    }
                }
                if (!additiveBindingShape(expectedShape, liveShape->second))
                    continue;
                if (found)
                    throw std::runtime_error("Ambiguous structural class: " + requested);
                found = candidate;
            }
        }
        if (!found)
            throw std::runtime_error("Missing structural class: " + requested);
        ++resolvedClasses;
    }
    if (!found)
        throw std::runtime_error("Class not found: " + requested);
    if (migrationSpec) {
        auto assigned = classMigrations.find(found);
        if (assigned != classMigrations.end() && assigned->second != migrationSpec)
            throw std::runtime_error("Different logical migration types share a runtime type: " + requested);
        classMigrations[found] = migrationSpec;
    }
    classAliases[key] = found;
    if (spec)
        classSpecs[found] = spec;
    return found;
}
inline bool Api::equivalent(const char *expected, const void *actual) {
    std::string current = checkedText(typeName(actual));
    if (current == expected)
        return true;
    auto migration = migrationType(expected);
    if (!migration)
        migration = migrationType(expected, true);
    if (migration) {
        auto dot = std::string(expected).rfind('.');
        auto expectedClass = find(migration->image, dot == std::string::npos ? "" : std::string(expected).substr(0, dot).c_str(),
                                  dot == std::string::npos ? expected : expected + dot + 1);
        return classFromType(actual) == expectedClass;
    }
    auto spec = descriptor(std::string(expected));
    if (spec) {
        std::string name = spec->name;
        auto dot = name.rfind('.');
        auto expectedClass = find(spec->image, dot == std::string::npos ? "" : name.substr(0, dot).c_str(),
                                  dot == std::string::npos ? name.c_str() : name.substr(dot + 1).c_str());
        return classFromType(actual) == expectedClass;
    }
    // For closed generic/array signatures, translate only catalog-confirmed
    // renamed class tokens. Unknown tokens must continue to match literally.
    std::string translated;
    std::string text(expected);
    for (size_t i = 0; i < text.size();) {
        if (!bindingIdentifier(text[i]) && text[i] != '.' && text[i] != '`') {
            translated += text[i++];
            continue;
        }
        auto end = i + 1;
        while (end < text.size() && (bindingIdentifier(text[end]) || text[end] == '.' || text[end] == '`'))
            ++end;
        auto token = text.substr(i, end - i);
        auto tokenSpec = descriptor(token);
        auto tokenMigration = migrationType(token);
        if (!tokenMigration)
            tokenMigration = migrationType(token, true);
        if ((tokenSpec || tokenMigration) && coarseBinding(token) != token) {
            auto dot = token.rfind('.');
            auto c = find(tokenSpec ? tokenSpec->image : tokenMigration->image, dot == std::string::npos ? "" : token.substr(0, dot).c_str(),
                          dot == std::string::npos ? token.c_str() : token.substr(dot + 1).c_str());
            translated += fullName(c);
        } else
            translated += token;
        i = end;
    }
    return translated == current;
}
inline bool Api::signature(Method m, const BindingMethod &spec) {
    auto params = bindingParameters(spec.parameters);
    if (methodParamCount(m) != params.size() || !equivalent(spec.result, methodResult(m)))
        return false;
    for (unsigned i = 0; i < params.size(); ++i)
        if (!equivalent(params[i].c_str(), methodParam(m, i)))
            return false;
    return true;
}
inline Field Api::field(Class c, const char *name) {
    if (!bindingsEnabled)
        return fieldRaw(c, name);
    if (!c)
        return nullptr;
    auto key = std::to_string(reinterpret_cast<uintptr_t>(c)) + ":" + name;
    auto cached = fieldAliases.find(key);
    if (cached != fieldAliases.end())
        return cached->second;
    auto found = fieldRaw(c, name);
    for (Class owner = c; owner; owner = classParent(owner)) {
        auto migration = migrationField(owner, name);
        if (!migration)
            continue;
        auto valid = [&](Field f) {
            if (!f || fieldFlags(f) != migration->flags || !equivalent(migration->type, fieldType(f)))
                return false;
            auto offset = fieldOffset(f);
            return migration->flags & 16 ? offset >= 0 :
                   offset >= 16 && (!instanceSize || offset < instanceSize(owner));
        };
        auto mapped = fieldRaw(owner, migration->target);
        if (mapped && !valid(mapped))
            throw std::runtime_error(std::string("Migration field changed: ") + name);
        if (!mapped && !externalProfile) {
            void *iter{};
            unsigned count{};
            while (auto candidate = fields(owner, &iter)) {
                if (++count > 512)
                    throw std::runtime_error("Migration field matching bound");
                if (stableBinding(migration->target) != stableBinding(fieldName(candidate)) || !valid(candidate))
                    continue;
                if (mapped)
                    throw std::runtime_error(std::string("Ambiguous migrated field: ") + name);
                mapped = candidate;
            }
        }
        if (!mapped)
            throw std::runtime_error(std::string("Migration field unavailable: ") + name);
        fieldAliases[key] = mapped;
        ++resolvedFields;
        return mapped;
    }
    const BindingField *spec{};
    Class owner = c;
    for (unsigned depth = 0; owner && depth < 8 && !spec; ++depth) {
        auto cls = descriptor(owner);
        if (cls)
            for (unsigned i = 0; i < cls->fieldCount; ++i) {
                auto &f = bindingFields[cls->fieldStart + i];
                if (!strcmp(f.name, name)) {
                    spec = &f;
                    break;
                }
            }
        if (!spec)
            owner = classParent(owner);
    }
    if (spec) {
        auto valid = [&](Field f) {
            return bool(fieldFlags(f) & 16) == spec->isStatic && equivalent(spec->type, fieldType(f));
        };
        if (found && !valid(found))
            throw std::runtime_error(std::string("Named field signature changed: ") + name);
        if (!found) {
            void *iter{};
            unsigned count{};
            while (auto f = fields(owner, &iter)) {
                if (++count > 512)
                    throw std::runtime_error("Field matching bound exceeded");
                if (!valid(f))
                    continue;
                if (found)
                    throw std::runtime_error(std::string("Ambiguous structural field: ") + name);
                found = f;
            }
            if (found)
                ++resolvedFields;
        }
    }
    if (found)
        fieldAliases[key] = found;
    return found;
}
inline Method Api::method(Class c, const char *name, int argc) {
    if (!bindingsEnabled)
        return methodRaw(c, name, argc);
    if (!c)
        return nullptr;
    auto key = std::to_string(reinterpret_cast<uintptr_t>(c)) + ":" + name + ":" + std::to_string(argc);
    auto cached = methodAliases.find(key);
    if (cached != methodAliases.end())
        return cached->second;
    auto found = methodRaw(c, name, argc);
    for (Class owner = c; owner; owner = classParent(owner)) {
        auto migration = migrationMethod(owner, name, argc);
        if (!migration)
            continue;
        Method mapped{};
        void *iter{};
        const auto params = bindingParameters(migration->params);
        auto valid = [&](Method candidate) {
            unsigned impl{};
            if (methodParamCount(candidate) != params.size() || methodFlags(candidate, &impl) != migration->flags ||
                !equivalent(migration->result, methodResult(candidate)))
                return false;
            for (unsigned i = 0; i < params.size(); ++i)
                if (!equivalent(params[i].c_str(), methodParam(candidate, i)))
                    return false;
            return true;
        };
        unsigned count{};
        bool named{};
        while (auto candidate = methods(owner, &iter)) {
            if (++count > 2048)
                throw std::runtime_error("Migration method matching bound");
            if (strcmp(methodName(candidate), migration->target))
                continue;
            named = true;
            if (!valid(candidate))
                continue;
            if (mapped)
                throw std::runtime_error(std::string("Ambiguous migrated method: ") + name);
            mapped = candidate;
        }
        if (!mapped && !named && !externalProfile && obfuscatedBinding(migration->target)) {
            iter = nullptr;
            while (auto candidate = methods(owner, &iter)) {
                if (!obfuscatedBinding(methodName(candidate)) || !valid(candidate))
                    continue;
                if (mapped)
                    throw std::runtime_error(std::string("Ambiguous migrated method signature: ") + name);
                mapped = candidate;
            }
        }
        if (!mapped)
            throw std::runtime_error(std::string("Migration method changed: ") + name);
        methodAliases[key] = mapped;
        ++resolvedMethods;
        return mapped;
    }
    const BindingMethod *spec{};
    Class owner = c;
    for (unsigned depth = 0; owner && depth < 8 && !spec; ++depth) {
        auto cls = descriptor(owner);
        if (cls)
            for (unsigned i = 0; i < cls->methodCount; ++i) {
                const auto &m = bindingMethods[cls->methodStart + i];
                if (!strcmp(m.name, name) && int(bindingParameters(m.parameters).size()) == argc) {
                    if (spec)
                        throw std::runtime_error(std::string("Ambiguous baseline method signature: ") + name);
                    spec = &m;
                }
            }
        if (!spec)
            owner = classParent(owner);
    }
    if (spec) {
        if (found && !signature(found, *spec))
            throw std::runtime_error(std::string("Named method signature changed: ") + name);
        if (!found) {
            void *iter{};
            unsigned count{};
            while (auto m = methods(owner, &iter)) {
                if (++count > 2048)
                    throw std::runtime_error("Method matching bound exceeded");
                if (!signature(m, *spec))
                    continue;
                if (found)
                    throw std::runtime_error(std::string("Ambiguous structural method: ") + name);
                found = m;
            }
            if (found)
                ++resolvedMethods;
        }
    }
    if (found)
        methodAliases[key] = found;
    return found;
}
inline Method Api::requireTyped(Class c, const char *name, const std::vector<const char *> &params,
                                const char *result, bool isStatic) {
    Method found{};
    for (unsigned depth = 0; c && depth < 8; ++depth, c = classParent(c)) {
        auto migration = migrationMethod(c, name, int(params.size()));
        auto currentName = migration ? migration->target : name;
        void *iter{};
        unsigned count{};
        while (auto m = methods(c, &iter)) {
            if (++count > 2048)
                throw std::runtime_error("Typed overload enumeration bound");
            if (strcmp(checkedText(methodName(m)), currentName) || methodParamCount(m) != params.size())
                continue;
            unsigned impl{};
            if (bool(methodFlags(m, &impl) & 16) != isStatic || !equivalent(result, methodResult(m)))
                continue;
            bool matches = true;
            for (unsigned i = 0; i < params.size(); ++i)
                if (!equivalent(params[i], methodParam(m, i))) {
                    matches = false;
                    break;
                }
            if (!matches)
                continue;
            if (found)
                throw std::runtime_error(std::string("Ambiguous typed method: ") + name);
            found = m;
        }
        // A declared exact overload takes precedence over inherited hiding.
        if (found)
            return found;
    }
    throw std::runtime_error(std::string("Typed method unavailable: ") + name);
}
inline void Api::loadProfile(const std::filesystem::path &path) {
    if (externalProfile || !classMigrations.empty() || !fieldAliases.empty() || !methodAliases.empty())
        throw std::runtime_error("Cannot replace active runtime bindings");
    externalProfile = BindingProfile::load(path);
    typeMigrations = externalProfile->types.data(); typeMigrationCount = externalProfile->types.size();
    fieldMigrations = externalProfile->fields.data(); fieldMigrationCount = externalProfile->fields.size();
    methodMigrations = externalProfile->methods.data(); methodMigrationCount = externalProfile->methods.size();
    validateProfile();
}
inline void Api::validateProfile() {
    if (!externalProfile || !bindingsEnabled)
        throw std::runtime_error("External profile requires validated runtime ABI");
    std::unordered_map<std::string, Class> owners;
    // Verify all declared targets, including bindings used by optional features,
    // before any hooks can be installed. Never recover a stale external target.
    for (const auto &t : externalProfile->types) {
        auto image = findImage(t.image);
        std::string target = t.target;
        auto dot = target.rfind('.');
        auto c = classFromName(image, dot == std::string::npos ? "" : target.substr(0, dot).c_str(),
                               dot == std::string::npos ? target.c_str() : target.substr(dot + 1).c_str());
        if (!c) {
            auto count = imageClassCount(image);
            if (count > 100000) throw std::runtime_error("Profile class enumeration bound");
            for (unsigned i{}; i < count; ++i) {
                auto candidate = imageClass(image, i);
                if (!candidate || fullName(candidate) != target) continue;
                if (c) throw std::runtime_error("Ambiguous external type: " + target);
                c = candidate;
            }
        }
        if (!c || fullName(c) != target || shape(c) != t.shape)
            throw std::runtime_error("External type metadata changed: " + target);
        owners.emplace(t.name, c);
        classMigrations[c] = &t;
        migrationValidated[c] = true;
        classAliases[std::string(t.image) + ":" + t.name] = c;
        classAliases[std::string(t.image) + ":" + t.target] = c;
    }
    for (const auto &f : externalProfile->fields) {
        auto c = owners.at(f.owner);
        auto current = fieldRaw(c, f.target);
        if (!current || fieldFlags(current) != f.flags || fieldOffset(current) != f.offset ||
            std::strcmp(checkedText(typeName(fieldType(current))), f.type) ||
            (!(f.flags & 16) && (f.offset < 16 || f.offset >= instanceSize(c))))
            throw std::runtime_error(std::string("External field metadata changed: ") + f.owner + "." + f.name);
    }
    for (const auto &m : externalProfile->methods) {
        auto c = owners.at(m.owner);
        const auto params = bindingParameters(m.params);
        void *iterator{}; unsigned count{}, matches{};
        while (auto current = methods(c, &iterator)) {
            if (++count > 2048) throw std::runtime_error("Profile method enumeration bound");
            if (std::strcmp(checkedText(methodName(current)), m.target) || methodParamCount(current) != params.size()) continue;
            unsigned impl{};
            if (methodFlags(current, &impl) != m.flags || std::strcmp(checkedText(typeName(methodResult(current))), m.result)) continue;
            bool valid = true;
            for (unsigned i{}; i < params.size(); ++i)
                if (params[i] != checkedText(typeName(methodParam(current, i)))) valid = false;
            if (valid) ++matches;
        }
        if (matches != 1)
            throw std::runtime_error(std::string("External method metadata changed or ambiguous: ") + m.owner + "." + m.name);
    }
}
inline void Api::validateAbi() {
    const auto vector = find("UnityEngine.CoreModule.dll", "UnityEngine", "Vector3");
    const auto quaternion = find("UnityEngine.CoreModule.dll", "UnityEngine", "Quaternion");
    if (!isValueType(vector) || instanceSize(vector) != 28 || !isValueType(quaternion) ||
        instanceSize(quaternion) != 32)
        throw std::runtime_error("Unsupported Unity value ABI");
    for (const auto &pair : {std::pair<const char *, int>{"x", 16}, {"y", 20}, {"z", 24}}) {
        auto f = fieldRaw(vector, pair.first);
        if (!f || fieldOffset(f) != pair.second || strcmp(typeName(fieldType(f)), "System.Single") ||
            *reinterpret_cast<const void **>(static_cast<char *>(f) + 8) != fieldType(f))
            throw std::runtime_error("Unsupported FieldInfo/value layout");
    }
    auto camera = find("UnityEngine.CoreModule.dll", "UnityEngine", "Camera");
    auto m = methodRaw(camera, "WorldToScreenPoint", 1);
    if (!m || methodParamCount(m) != 1 || classFromType(methodResult(m)) != vector ||
        classFromType(methodParam(m, 0)) != vector ||
        *reinterpret_cast<const void *const *>(static_cast<const char *>(m) + 32) != methodResult(m) ||
        strcmp(*reinterpret_cast<const char *const *>(static_cast<const char *>(m) + 16), methodName(m)))
        throw std::runtime_error("Unsupported MethodInfo ABI");
    unsigned impl{};
    auto flags = methodFlags(m, &impl);
    unsigned short direct{};
    memcpy(&direct, static_cast<const char *>(m) + 68, 2);
    if ((flags & 0xffff) != direct || flags & 16)
        throw std::runtime_error("Unsupported method flag ABI");
    auto array = arrayNew(vector, 2);
    if (!RuntimeImage::readable(array, 56))
        throw std::runtime_error("Unsupported array allocation/header");
    auto arrayClass = *static_cast<Class *>(array);
    size_t length{};
    memcpy(&length, static_cast<char *>(array) + 24, 8);
    if (length != 2 || elementClass(arrayClass) != vector || elementSize(arrayClass) != 12)
        throw std::runtime_error("Unsupported managed array ABI");
    bindingsEnabled = true;
}
