// Minimal KeyValues parser (VMT files, entity lump) used by the converter.
using System;
using System.Collections.Generic;
using System.Text;

namespace Portal3DS
{
    public class KVNode
    {
        public string Key;
        public string Value; // null if block
        public List<KVNode> Children = new List<KVNode>();

        public KVNode Child(string key)
        {
            foreach (var c in Children) if (string.Equals(c.Key, key, StringComparison.OrdinalIgnoreCase)) return c;
            return null;
        }
        public string Get(string key)
        {
            var c = Child(key);
            return c == null ? null : c.Value;
        }
        public void Set(string key, string value)
        {
            var c = Child(key);
            if (c == null) { c = new KVNode(); c.Key = key; Children.Add(c); }
            c.Value = value;
        }
    }

    public static class KeyValues
    {
        public static List<KVNode> Parse(string text)
        {
            int pos = 0;
            return ParseBlock(text, ref pos);
        }

        static List<KVNode> ParseBlock(string t, ref int pos)
        {
            var list = new List<KVNode>();
            while (true)
            {
                string key = Token(t, ref pos);
                if (key == null || key == "}") break;
                if (key == "{") continue;
                string next = Token(t, ref pos);
                if (next == null) break;
                var n = new KVNode();
                n.Key = key;
                if (next == "{")
                {
                    n.Children = ParseBlock(t, ref pos);
                }
                else
                {
                    n.Value = next;
                    // Skip optional conditional e.g. [$X360]
                    int save = pos;
                    string maybe = Token(t, ref pos);
                    if (maybe == null || !maybe.StartsWith("[")) pos = save;
                }
                list.Add(n);
            }
            return list;
        }

        static string Token(string t, ref int pos)
        {
            while (pos < t.Length)
            {
                char c = t[pos];
                if (char.IsWhiteSpace(c)) { pos++; continue; }
                if (c == '/' && pos + 1 < t.Length && t[pos + 1] == '/')
                {
                    while (pos < t.Length && t[pos] != '\n') pos++;
                    continue;
                }
                break;
            }
            if (pos >= t.Length) return null;
            char ch = t[pos];
            if (ch == '{' || ch == '}') { pos++; return ch.ToString(); }
            var sb = new StringBuilder();
            if (ch == '"')
            {
                pos++;
                while (pos < t.Length && t[pos] != '"')
                {
                    sb.Append(t[pos]);
                    pos++;
                }
                pos++;
                return sb.ToString();
            }
            while (pos < t.Length && !char.IsWhiteSpace(t[pos]) && t[pos] != '{' && t[pos] != '}' && t[pos] != '"')
            {
                sb.Append(t[pos]);
                pos++;
            }
            return sb.ToString();
        }

        /// <summary>Parses the BSP entity lump into a list of key/value pair lists (keys may repeat - outputs).</summary>
        public static List<List<KeyValuePair<string, string>>> ParseEntities(string text)
        {
            var ents = new List<List<KeyValuePair<string, string>>>();
            int pos = 0;
            List<KeyValuePair<string, string>> cur = null;
            while (true)
            {
                string tok = Token(text, ref pos);
                if (tok == null) break;
                if (tok == "{") { cur = new List<KeyValuePair<string, string>>(); continue; }
                if (tok == "}") { if (cur != null) ents.Add(cur); cur = null; continue; }
                string val = Token(text, ref pos);
                if (cur != null && val != null) cur.Add(new KeyValuePair<string, string>(tok, val));
            }
            return ents;
        }
    }
}
