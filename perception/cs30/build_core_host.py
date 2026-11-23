"""Run full core CTest with this computer's GCC 6 / Win32 toolchain.
Generated C++17 and Win32 thread adapters stay under build/, never in the HAP.
"""
import subprocess,os
from pathlib import Path
from build_find_host import ROOT,build

def main():
 build()
 compat=ROOT/'build/find-host/gcc6'
 (compat/'charconv').write_text(r'''#pragma once
#include <system_error>
#include <limits>
#include <type_traits>
namespace std {
struct from_chars_result { const char* ptr; errc ec; };
template<class T> from_chars_result from_chars(const char* b,const char* e,T& out){
 if(b==e)return {b,errc::invalid_argument};
 const char* p=b;bool neg=false;if(*p=='-' && is_signed<T>::value){neg=true;++p;}
 if(p==e||*p<'0'||*p>'9')return {b,errc::invalid_argument};
 using U=typename make_unsigned<T>::type;U x=0,limit=neg?U(numeric_limits<T>::max())+1:U(numeric_limits<T>::max());bool overflow=false;
 while(p!=e && *p>='0'&&*p<='9'){U digit=U(*p-'0');if(x>(limit-digit)/10)overflow=true;else x=x*10+digit;++p;}
 if(overflow)return {p,errc::result_out_of_range};
 out=neg?T(U(0)-x):T(x);return {p,errc{}};
}}
''')
 # GCC's Win32 build has no std::thread/condition_variable; use actual Win32
 # synchronization, including releasing/reacquiring the mutex during waits.
 (compat/'mutex').write_text(r'''#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#undef near
#undef far
#include <utility>
namespace std {
class mutex { CRITICAL_SECTION cs_; public:
 mutex(){InitializeCriticalSection(&cs_);} ~mutex(){DeleteCriticalSection(&cs_);}
 mutex(const mutex&)=delete;mutex& operator=(const mutex&)=delete;
 void lock(){EnterCriticalSection(&cs_);}void unlock(){LeaveCriticalSection(&cs_);}
 bool try_lock(){return TryEnterCriticalSection(&cs_)!=0;}
 CRITICAL_SECTION* native_handle(){return &cs_;}
};
using recursive_mutex=mutex;
template<class M> class lock_guard {M& m_;public:explicit lock_guard(M&m):m_(m){m_.lock();}~lock_guard(){m_.unlock();}};
template<class M> class unique_lock {M* m_;bool owns_;public:explicit unique_lock(M&m):m_(&m),owns_(true){m_->lock();}~unique_lock(){if(owns_)m_->unlock();}M* mutex(){return m_;}void unlock(){m_->unlock();owns_=false;}void lock(){m_->lock();owns_=true;}};
}
''')
 (compat/'condition_variable').write_text(r'''#pragma once
#include <mutex>
namespace std {
class condition_variable { void* cv_=nullptr;
 using Wake=void (WINAPI*)(void*);using Wait=BOOL (WINAPI*)(void*,CRITICAL_SECTION*,DWORD);
 Wake wake_=reinterpret_cast<Wake>(GetProcAddress(GetModuleHandleA("kernel32.dll"),"WakeConditionVariable"));
 Wake all_=reinterpret_cast<Wake>(GetProcAddress(GetModuleHandleA("kernel32.dll"),"WakeAllConditionVariable"));
 Wait wait_=reinterpret_cast<Wait>(GetProcAddress(GetModuleHandleA("kernel32.dll"),"SleepConditionVariableCS"));
 public:condition_variable()=default;
 void notify_one(){wake_(&cv_);}void notify_all(){all_(&cv_);}
 void wait(unique_lock<mutex>& lock){wait_(&cv_,lock.mutex()->native_handle(),INFINITE);}
 template<class Pred>void wait(unique_lock<mutex>& lock,Pred pred){while(!pred())wait(lock);}
};
}
''')
 (compat/'thread').write_text(r'''#pragma once
#include <mutex>
#include <process.h>
#include <functional>
#include <chrono>
#include <exception>
namespace std {
class thread {HANDLE h_=nullptr;
 static unsigned __stdcall run(void* p){auto f=static_cast<function<void()>*>(p);try{(*f)();}catch(...){delete f;terminate();}delete f;return 0;}
 public:thread()=default;thread(const thread&)=delete;thread& operator=(const thread&)=delete;
 template<class F>explicit thread(F f){auto fn=new function<void()>(std::move(f));h_=reinterpret_cast<HANDLE>(_beginthreadex(nullptr,0,run,fn,0,nullptr));if(!h_){delete fn;throw runtime_error("_beginthreadex failed");}}
 thread(thread&&o)noexcept:h_(o.h_){o.h_=nullptr;}
 thread&operator=(thread&&o)noexcept{if(h_)terminate();h_=o.h_;o.h_=nullptr;return *this;}
 ~thread(){if(h_)terminate();}bool joinable()const{return h_!=nullptr;}
 void join(){WaitForSingleObject(h_,INFINITE);CloseHandle(h_);h_=nullptr;}
};
namespace this_thread {template<class R,class P>void sleep_for(const chrono::duration<R,P>&d){auto ms=chrono::duration_cast<chrono::milliseconds>(d).count();Sleep(static_cast<DWORD>(ms>0?ms:0));}}
}
''')
 cmake=Path('D:/DevEco Studio/sdk/default/openharmony/native/build-tools/cmake/bin/cmake.exe')
 ninja=cmake.with_name('ninja.exe');out=ROOT/'build/core-find-win32'
 flags='-msse2 -mfpmath=sse -D__USE_MINGW_ANSI_STDIO=1 -I'+str(compat).replace('\\','/')+' -include '+str(compat/'algorithm_compat.h').replace('\\','/')
 subprocess.run([str(cmake),'-S',str(ROOT/'core'),'-B',str(out),'-G','Ninja','-DCMAKE_MAKE_PROGRAM='+str(ninja),'-DCMAKE_C_COMPILER=D:/MinGW/bin/gcc.exe','-DCMAKE_CXX_COMPILER=D:/MinGW/bin/g++.exe','-DCMAKE_CXX_FLAGS='+flags,'-DPython3_EXECUTABLE='+__import__('sys').executable],check=True)
 subprocess.run([str(cmake),'--build',str(out),'-j','6'],check=True)
 subprocess.run([str(cmake.with_name('ctest.exe')),'--test-dir',str(out),'--output-on-failure'],check=True)
if __name__=='__main__':main()
