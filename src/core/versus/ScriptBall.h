// license:GPLv3+

#pragma once

// The number of the ball being played on a table without a ROM, from the script's own variables. Only variables are
// read, never a function: calling one could change the game. Game thread.
//
// Of 140 such tables 76 count BallInPlay, 46 keep BallsRemaining of every player, 7 use CurrentBall or Ball.
class ScriptBall final
{
public:
   // 0: between games, or this script keeps it some other way
   int Read(IDispatch *const script)
   {
      if (!Found() && m_tries < 5) // the script may still be setting up its variables
      {
         m_tries++;
         Find(script);
      }
      int v = 0;
      if (Number(script, IN_PLAY, v))
         return Sane(v);
      if (Has(REMAINING) && Has(PLAYER))
      {
         int player = 0, left = 0;
         if (!Number(script, PLAYER, player) || !Number(script, REMAINING, left, player) || left <= 0)
         {
            m_playing = false; // the game is over, or none has begun
            return 0;
         }
         // How many a game has is mostly a Const, and those cannot be read: it is what a player begins with. One that is
         // left after somebody else's last ball is not a beginning.
         if (!m_playing && (left > 1 || m_each == 0))
            m_each = left;
         m_playing = true;
         return Sane(m_each - left + 1);
      }
      return (Number(script, CURRENT, v) || Number(script, BALL, v)) ? Sane(v) : 0;
   }

private:
   enum Name { IN_PLAY, REMAINING, PLAYER, CURRENT, BALL, NAMES };

   static int Sane(const int v) { return (v >= 1 && v <= 10) ? v : 0; }
   bool Has(const Name n) const { return m_has[n]; }
   bool Found() const { return m_has[IN_PLAY] || m_has[REMAINING] || m_has[CURRENT] || m_has[BALL]; }

   static bool Same(const OLECHAR *a, const char *b)
   {
      for (; *a && *b; a++, b++)
         if (((*a >= 'A' && *a <= 'Z') ? *a + 32 : *a) != *b)
            return false;
      return !*a && !*b;
   }

   void Find(IDispatch *const script)
   {
      static const char *const names[NAMES] = { "ballinplay", "ballsremaining", "currentplayer", "currentball", "ball" };
      ITypeInfo *info = nullptr;
      if (FAILED(script->GetTypeInfo(0, LOCALE_USER_DEFAULT, &info)) || !info)
         return;
      TYPEATTR *all = nullptr;
      if (SUCCEEDED(info->GetTypeAttr(&all)) && all)
      {
         for (UINT i = 0; i < all->cVars; i++)
         {
            VARDESC *var = nullptr;
            if (FAILED(info->GetVarDesc(i, &var)) || !var)
               continue;
            BSTR name = nullptr;
            UINT got = 0;
            if (SUCCEEDED(info->GetNames(var->memid, &name, 1, &got)) && got == 1 && name)
            {
               for (int n = 0; n < NAMES; n++)
                  if (Same(name, names[n]))
                  {
                     LPOLESTR text = name;
                     m_has[n] = SUCCEEDED(script->GetIDsOfNames(IID_NULL, &text, 1, LOCALE_USER_DEFAULT, &m_ids[n]));
                  }
               SysFreeString(name);
            }
            info->ReleaseVarDesc(var);
         }
         info->ReleaseTypeAttr(all);
      }
      info->Release();
   }

   // A number, or with at the number at that place of an array. False for anything else, like the True of a table that
   // only notes whether a ball is in play.
   bool Number(IDispatch *const script, const Name n, int &out, const int at = -1) const
   {
      if (!m_has[n])
         return false;
      DISPPARAMS none = { nullptr, nullptr, 0, 0 };
      VARIANT v;
      VariantInit(&v);
      bool good = SUCCEEDED(script->Invoke(m_ids[n], IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, &v, nullptr, nullptr));
      if (good)
      {
         const VARIANT *p = &v;
         if (V_VT(p) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(p))
            p = V_VARIANTREF(p);
         good = at < 0 ? ToInt(*p, out) : ElementToInt(*p, at, out);
      }
      VariantClear(&v);
      return good;
   }

   static bool ElementToInt(const VARIANT &v, const int at, int &out)
   {
      if (!(V_VT(&v) & VT_ARRAY))
         return false;
      SAFEARRAY *const a = (V_VT(&v) & VT_BYREF) ? (V_ARRAYREF(&v) ? *V_ARRAYREF(&v) : nullptr) : V_ARRAY(&v);
      VARTYPE type = VT_EMPTY;
      LONG from = 0, to = -1;
      if (!a || SafeArrayGetDim(a) != 1 || FAILED(SafeArrayGetVartype(a, &type)) || type != VT_VARIANT || FAILED(SafeArrayGetLBound(a, 1, &from)) || FAILED(SafeArrayGetUBound(a, 1, &to))
         || at < from || at > to)
         return false;
      LONG i = at;
      VARIANT e;
      VariantInit(&e);
      const bool good = SUCCEEDED(SafeArrayGetElement(a, &i, &e)) && ToInt(e, out);
      VariantClear(&e);
      return good;
   }

   static bool ToInt(const VARIANT &v, int &out)
   {
      switch (V_VT(&v))
      {
      case VT_I1: case VT_I2: case VT_I4: case VT_I8: case VT_UI1: case VT_UI2: case VT_UI4: case VT_UI8: case VT_INT: case VT_UINT: case VT_R4: case VT_R8: break;
      default: return false;
      }
      VARIANT d;
      VariantInit(&d);
      if (FAILED(VariantChangeType(&d, const_cast<VARIANT *>(&v), 0, VT_R8)) || !(V_R8(&d) > -1000. && V_R8(&d) < 1000.))
         return false;
      out = (int)V_R8(&d);
      return true;
   }

   DISPID m_ids[NAMES] = {};
   bool m_has[NAMES] = {};
   int m_tries = 0;
   int m_each = 0;
   bool m_playing = false;
};
