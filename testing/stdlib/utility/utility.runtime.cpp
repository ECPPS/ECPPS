#include <utility>

int main(void)
{
     int value = 1;
     int replacement = 2;

     if (std::exchange(value, replacement) != 1 || value != 2)
     {
          return 1;
     }

     int&& rvalue = std::move(value);
     if (&rvalue != &value)
     {
          return 2;
     }

     int& forwardedLvalue = std::forward<int&>(value);
     int&& forwardedRvalue = std::forward<int>(value);
     if (&forwardedLvalue != &value || &forwardedRvalue != &value)
     {
          return 3;
     }

     return 0;
}
